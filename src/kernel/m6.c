#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "arch/x86_64/idt.h"
#include "kernel/m6.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"

#define ACPI_MAX_TABLE_SIZE 0x100000U
#define M6_MAX_IOAPICS 8U
#define M6_MAX_ISOS 16U
#define M6_MMIO_BASE 0xFFFFC00000000000ULL
#define LAPIC_PAGE 0x000ULL
#define IOAPIC_PAGE 0x1000ULL

#define LAPIC_ID 0x020U
#define LAPIC_TPR 0x080U
#define LAPIC_EOI 0x0B0U
#define LAPIC_SVR 0x0F0U
#define LAPIC_LVT_TIMER 0x320U
#define LAPIC_TIMER_DIVIDE 0x3E0U
#define LAPIC_TIMER_INITIAL 0x380U
#define LAPIC_TIMER_CURRENT 0x390U

#define APIC_SPURIOUS_VECTOR 0xFFU
#define APIC_TIMER_VECTOR 0xFEU

typedef struct __attribute__((packed)) {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
} rsdp_v1_t;

typedef struct __attribute__((packed)) {
    rsdp_v1_t first;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} rsdp_v2_t;

typedef struct __attribute__((packed)) {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_header_t;

typedef struct {
    uint64_t address;
    uint32_t gsi_base;
    uint32_t entries;
    volatile uint32_t *registers;
} ioapic_t;

typedef struct {
    uint8_t source;
    uint32_t gsi;
    uint16_t flags;
} iso_t;

typedef struct {
    uint8_t type;
    uint8_t length;
    uint8_t processor_id;
    uint8_t apic_id;
    uint32_t flags;
} __attribute__((packed)) madt_lapic_t;

typedef struct {
    uint8_t type;
    uint8_t length;
    uint8_t id;
    uint8_t reserved;
    uint32_t address;
    uint32_t gsi_base;
} __attribute__((packed)) madt_ioapic_t;

typedef struct {
    uint8_t type;
    uint8_t length;
    uint8_t bus;
    uint8_t source;
    uint32_t gsi;
    uint16_t flags;
} __attribute__((packed)) madt_iso_t;

typedef struct {
    uint8_t type;
    uint8_t length;
    uint16_t reserved;
    uint64_t address;
} __attribute__((packed)) madt_lapic_override_t;

typedef struct {
    uint8_t type;
    uint8_t length;
    uint16_t reserved;
    uint32_t apic_id;
    uint32_t flags;
    uint32_t processor_uid;
} __attribute__((packed)) madt_x2apic_t;

typedef struct {
    uint64_t base;
    uint16_t segment;
    uint8_t start_bus;
    uint8_t end_bus;
    uint32_t reserved;
} __attribute__((packed)) mcfg_entry_t;

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) idtr_t;

static uint32_t cpu_apic_ids[M6_MAX_CPUS];
static uint32_t cpu_count;
static ioapic_t ioapics[M6_MAX_IOAPICS];
static uint32_t ioapic_count;
static iso_t isos[M6_MAX_ISOS];
static uint32_t iso_count;
static volatile uint32_t *lapic;
static volatile uint64_t ticks;
static uint64_t ecam_base;
static uint32_t timer_reload;

static uint32_t read_u32_unaligned(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static uint64_t read_u64_unaligned(const uint8_t *bytes) {
    return (uint64_t)read_u32_unaligned(bytes) |
           ((uint64_t)read_u32_unaligned(bytes + 4) << 32);
}

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t low;
    uint32_t high;
    __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"((uint32_t)value),
                      "d"((uint32_t)(value >> 32)));
}

static inline uint32_t lapic_read(uint32_t reg) {
    return lapic[reg / sizeof(uint32_t)];
}

static inline void lapic_write(uint32_t reg, uint32_t value) {
    lapic[reg / sizeof(uint32_t)] = value;
    (void)lapic[LAPIC_ID / sizeof(uint32_t)];
}

static uint8_t *physical_pointer(uint64_t address) {
    if (address >= 0xFFFF800000000000ULL) {
        return (uint8_t *)(uintptr_t)address;
    }
    return (uint8_t *)(uintptr_t)vmm_phys_to_hhdm(address);
}

static bool checksum_valid(const void *data, size_t length) {
    const uint8_t *bytes = data;
    uint8_t sum = 0;
    for (size_t i = 0; i < length; ++i) {
        sum = (uint8_t)(sum + bytes[i]);
    }
    return sum == 0;
}

static acpi_header_t *acpi_table(uint64_t physical_address) {
    if (physical_address == 0) {
        return NULL;
    }
    acpi_header_t *header = (acpi_header_t *)physical_pointer(physical_address);
    if (header->length < sizeof(*header) || header->length > ACPI_MAX_TABLE_SIZE ||
        !checksum_valid(header, header->length)) {
        return NULL;
    }
    return header;
}

static uint64_t find_table(acpi_header_t *root, bool xsdt, const char signature[4]) {
    if (root == NULL) {
        return 0;
    }
    size_t entry_size = xsdt ? sizeof(uint64_t) : sizeof(uint32_t);
    size_t entries_size = root->length - sizeof(*root);
    if (entries_size % entry_size != 0) {
        return 0;
    }
    uint8_t *entries = (uint8_t *)root + sizeof(*root);
    for (size_t offset = 0; offset < entries_size; offset += entry_size) {
        uint64_t address = xsdt ? read_u64_unaligned(entries + offset)
                                : read_u32_unaligned(entries + offset);
        acpi_header_t *table = acpi_table(address);
        if (table != NULL && table->signature[0] == signature[0] &&
            table->signature[1] == signature[1] &&
            table->signature[2] == signature[2] &&
            table->signature[3] == signature[3]) {
            return address;
        }
    }
    return 0;
}

static bool parse_madt(acpi_header_t *header, uint64_t *lapic_address) {
    if (header == NULL || header->length < sizeof(*header) + 8U) {
        return false;
    }
    uint8_t *cursor = (uint8_t *)header + sizeof(*header) + 8U;
    uint8_t *end = (uint8_t *)header + header->length;
    while (cursor + 2U <= end) {
        uint8_t type = cursor[0];
        uint8_t length = cursor[1];
        if (length < 2U || cursor + length > end) {
            return false;
        }
        if (type == 0U && length >= sizeof(madt_lapic_t)) {
            madt_lapic_t *entry = (madt_lapic_t *)cursor;
            if ((entry->flags & 3U) != 0 && cpu_count < M6_MAX_CPUS) {
                cpu_apic_ids[cpu_count++] = entry->apic_id;
            }
        } else if (type == 9U && length >= sizeof(madt_x2apic_t)) {
            madt_x2apic_t *entry = (madt_x2apic_t *)cursor;
            if ((entry->flags & 3U) != 0 && cpu_count < M6_MAX_CPUS) {
                cpu_apic_ids[cpu_count++] = entry->apic_id;
            }
        } else if (type == 1U && length >= sizeof(madt_ioapic_t) &&
                   ioapic_count < M6_MAX_IOAPICS) {
            madt_ioapic_t *entry = (madt_ioapic_t *)cursor;
            ioapic_t *io = &ioapics[ioapic_count++];
            io->address = entry->address;
            io->gsi_base = entry->gsi_base;
        } else if (type == 2U && length >= sizeof(madt_iso_t) &&
                   iso_count < M6_MAX_ISOS) {
            madt_iso_t *entry = (madt_iso_t *)cursor;
            if (entry->bus == 0) {
                isos[iso_count].source = entry->source;
                isos[iso_count].gsi = entry->gsi;
                isos[iso_count++].flags = entry->flags;
            }
        } else if (type == 5U && length >= sizeof(madt_lapic_override_t)) {
            madt_lapic_override_t *entry = (madt_lapic_override_t *)cursor;
            *lapic_address = entry->address;
        }
        cursor += length;
    }
    return cursor == end && cpu_count != 0 && ioapic_count != 0;
}

static bool parse_mcfg(acpi_header_t *header) {
    if (header == NULL || header->length < sizeof(*header) + 8U + sizeof(mcfg_entry_t)) {
        return false;
    }
    mcfg_entry_t *entry = (mcfg_entry_t *)((uint8_t *)header + sizeof(*header) + 8U);
    ecam_base = entry->base;
    return ecam_base != 0;
}

static bool map_mmio(uint64_t virtual_address, uint64_t physical_address) {
    uint64_t page = physical_address & ~(VMM_PAGE_SIZE - 1U);
    uint64_t offset = physical_address - page;
    return vmm_map_mmio_uc(virtual_address, page, VMM_PAGE_SIZE) &&
           offset == 0;
}

static uint32_t ioapic_read(ioapic_t *io, uint8_t reg) {
    io->registers[0] = reg;
    return io->registers[4];
}

static void ioapic_write(ioapic_t *io, uint8_t reg, uint32_t value) {
    io->registers[0] = reg;
    io->registers[4] = value;
}

static bool pit_calibrate(uint32_t *reload) {
    uint8_t speaker = inb(0x61);
    outb(0x61, (uint8_t)(speaker & ~1U));
    outb(0x43, 0xB0);
    const uint16_t pit_count = 11932U;
    outb(0x42, (uint8_t)pit_count);
    outb(0x42, (uint8_t)(pit_count >> 8));
    outb(0x61, (uint8_t)((speaker & ~2U) | 1U));

    lapic_write(LAPIC_TIMER_DIVIDE, 0x3U);
    lapic_write(LAPIC_LVT_TIMER, (1U << 16) | APIC_TIMER_VECTOR);
    lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFFU);
    uint32_t before = lapic_read(LAPIC_TIMER_CURRENT);
    uint32_t timeout = 100000000U;
    while (timeout != 0 && (inb(0x61) & 0x20U) == 0) {
        --timeout;
        __asm__ volatile ("pause");
    }
    uint32_t after = lapic_read(LAPIC_TIMER_CURRENT);
    outb(0x61, (uint8_t)(speaker & ~1U));
    uint32_t elapsed = before - after;
    if (timeout == 0 || elapsed == 0) {
        return false;
    }
    *reload = elapsed;
    return true;
}

typedef struct {
    uint64_t opaque;
} interrupt_frame_t;

__attribute__((interrupt))
static void timer_interrupt_handler(interrupt_frame_t *frame) {
    (void)frame;
    ++ticks;
    lapic_write(LAPIC_EOI, 0);
    thread_schedule_from_timer();
}

__attribute__((interrupt))
static void spurious_interrupt_handler(interrupt_frame_t *frame) {
    (void)frame;
}

static bool install_gate(uint8_t vector, uintptr_t handler, idt_entry_t *idt) {
    idt_entry_t *gate = &idt[vector];
    gate->offset_low = (uint16_t)handler;
    gate->selector = idt[3].selector;
    gate->ist = 0;
    gate->type_attributes = 0x8EU;
    gate->offset_mid = (uint16_t)(handler >> 16);
    gate->offset_high = (uint32_t)(handler >> 32);
    gate->reserved = 0;
    return true;
}

static bool install_apic_gates(void) {
    idtr_t idtr;
    __asm__ volatile ("sidt %0" : "=m"(idtr));
    if (idtr.base == 0 ||
        (uint32_t)idtr.limit + 1U <
            (APIC_SPURIOUS_VECTOR + 1U) * sizeof(idt_entry_t)) {
        return false;
    }
    idt_entry_t *idt = (idt_entry_t *)(uintptr_t)idtr.base;
    return install_gate(APIC_TIMER_VECTOR,
                        (uintptr_t)timer_interrupt_handler, idt) &&
           install_gate(APIC_SPURIOUS_VECTOR,
                        (uintptr_t)spurious_interrupt_handler, idt);
}

static void mask_legacy_pic(void) {
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);
}

bool m6_init(uint64_t rsdp_address) {
    if (rsdp_address == 0) {
        return false;
    }
    rsdp_v1_t *rsdp = (rsdp_v1_t *)physical_pointer(rsdp_address);
    if (rsdp->signature[0] != 'R' || rsdp->signature[1] != 'S' ||
        rsdp->signature[2] != 'D' || rsdp->signature[3] != ' ' ||
        rsdp->signature[4] != 'P' || rsdp->signature[5] != 'T' ||
        rsdp->signature[6] != 'R' || rsdp->signature[7] != ' ' ||
        !checksum_valid(rsdp, sizeof(*rsdp))) {
        return false;
    }
    bool xsdt = false;
    uint64_t root_address = rsdp->rsdt_address;
    if (rsdp->revision >= 2U) {
        rsdp_v2_t *extended = (rsdp_v2_t *)rsdp;
        if (extended->length < sizeof(*extended) ||
            extended->length > 4096U ||
            !checksum_valid(extended, extended->length)) {
            return false;
        }
        if (extended->xsdt_address != 0) {
            xsdt = true;
            root_address = extended->xsdt_address;
        }
    }
    acpi_header_t *root = acpi_table(root_address);
    if (root == NULL ||
        (xsdt ? (root->signature[0] != 'X' || root->signature[1] != 'S' ||
                 root->signature[2] != 'D' || root->signature[3] != 'T')
              : (root->signature[0] != 'R' || root->signature[1] != 'S' ||
                 root->signature[2] != 'D' || root->signature[3] != 'T'))) {
        return false;
    }

    uint64_t madt_address = find_table(root, xsdt, "APIC");
    if (madt_address == 0) {
        return false;
    }
    acpi_header_t *madt = acpi_table(madt_address);
    if (madt == NULL) {
        return false;
    }
    uint64_t lapic_address = read_u32_unaligned((uint8_t *)madt + sizeof(*madt));
    if (!parse_madt(madt, &lapic_address)) {
        return false;
    }
    uint64_t mcfg_address = find_table(root, xsdt, "MCFG");
    (void)parse_mcfg(acpi_table(mcfg_address));

    mask_legacy_pic();
    uint64_t apic_base_msr = rdmsr(0x1BU);
    uint64_t msr_address = apic_base_msr & 0x000FFFFFFFFFF000ULL;
    if (msr_address != lapic_address) {
        apic_base_msr = (apic_base_msr & ~0x000FFFFFFFFFF000ULL) |
                        (lapic_address & 0x000FFFFFFFFFF000ULL);
    }
    if ((apic_base_msr & (1ULL << 10)) != 0) {
        wrmsr(0x1BU, apic_base_msr & ~((1ULL << 10) | (1ULL << 11)));
        apic_base_msr &= ~(1ULL << 10);
    }
    apic_base_msr |= 1ULL << 11;
    wrmsr(0x1BU, apic_base_msr);

    if (!map_mmio(M6_MMIO_BASE + LAPIC_PAGE, lapic_address)) {
        return false;
    }
    lapic = (volatile uint32_t *)(uintptr_t)(M6_MMIO_BASE + LAPIC_PAGE);
    for (uint32_t i = 0; i < ioapic_count; ++i) {
        uint64_t address = ioapics[i].address;
        if (!map_mmio(M6_MMIO_BASE + IOAPIC_PAGE * (i + 1U), address)) {
            return false;
        }
        ioapics[i].registers = (volatile uint32_t *)(uintptr_t)
            (M6_MMIO_BASE + IOAPIC_PAGE * (i + 1U));
        uint32_t version = ioapic_read(&ioapics[i], 1U);
        ioapics[i].entries = ((version >> 16) & 0xFFU) + 1U;
        if (ioapics[i].entries > 120U) {
            return false;
        }
        for (uint32_t pin = 0; pin < ioapics[i].entries; ++pin) {
            uint8_t low_reg = (uint8_t)(0x10U + pin * 2U);
            ioapic_write(&ioapics[i], low_reg,
                         ioapic_read(&ioapics[i], low_reg) | (1U << 16));
        }
    }

    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SVR, (1U << 8) | APIC_SPURIOUS_VECTOR);
    if (!install_apic_gates() || !pit_calibrate(&timer_reload)) {
        return false;
    }
    lapic_write(LAPIC_TIMER_DIVIDE, 0x3U);
    lapic_write(LAPIC_LVT_TIMER, (1U << 17) | APIC_TIMER_VECTOR);
    lapic_write(LAPIC_TIMER_INITIAL, timer_reload);
    __asm__ volatile ("sti");
    return true;
}

uint32_t m6_cpu_apic_id_count(void) {
    return cpu_count;
}

uint32_t m6_cpu_apic_id(uint32_t index) {
    return index < cpu_count ? cpu_apic_ids[index] : 0xFFFFFFFFU;
}

uint64_t m6_ecam_base(void) {
    return ecam_base;
}

uint64_t m6_timer_ticks(void) {
    return ticks;
}

void sleep_ms(uint64_t milliseconds) {
    uint64_t target = ticks + (milliseconds + 9U) / 10U;
    while ((int64_t)(ticks - target) < 0) {
        __asm__ volatile ("sti; hlt");
    }
}

bool m6_ioapic_set_redirection(uint8_t irq, uint8_t vector,
                               uint8_t destination_apic_id) {
    uint32_t gsi = irq;
    uint16_t flags = 0;
    for (uint32_t i = 0; i < iso_count; ++i) {
        if (isos[i].source == irq) {
            gsi = isos[i].gsi;
            flags = isos[i].flags;
            break;
        }
    }
    ioapic_t *io = NULL;
    uint32_t pin = 0;
    for (uint32_t i = 0; i < ioapic_count; ++i) {
        if (gsi >= ioapics[i].gsi_base &&
            gsi - ioapics[i].gsi_base < ioapics[i].entries) {
            io = &ioapics[i];
            pin = gsi - io->gsi_base;
            break;
        }
    }
    if (io == NULL || vector < 0x20U) {
        return false;
    }

    uint32_t polarity = flags & 3U;
    uint32_t trigger = (flags >> 2) & 3U;
    if (polarity == 2U || trigger == 2U) {
        return false;
    }
    uint64_t redirection = vector | (1ULL << 16);
    if (polarity == 3U) {
        redirection |= 1ULL << 13;
    }
    if (trigger == 3U) {
        redirection |= 1ULL << 15;
    }
    redirection |= (uint64_t)destination_apic_id << 56;
    uint8_t low_reg = (uint8_t)(0x10U + pin * 2U);
    ioapic_write(io, (uint8_t)(low_reg + 1U), (uint32_t)(redirection >> 32));
    ioapic_write(io, low_reg, (uint32_t)redirection);
    return true;
}
