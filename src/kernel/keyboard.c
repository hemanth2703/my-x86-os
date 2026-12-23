#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "arch/x86_64/idt.h"
#include "kernel/keyboard.h"
#include "kernel/m6.h"
#include "kernel/vmm.h"

#define KBD_VECTOR 0x31U
#define KBD_RING_SIZE 256U
#define KBD_RING_MASK (KBD_RING_SIZE - 1U)
#define I8042_STATUS 0x64U
#define I8042_COMMAND 0x64U
#define I8042_DATA 0x60U
#define I8042_TIMEOUT 100000U
#define M6_MMIO_BASE 0xFFFFC00000000000ULL
#define IOAPIC_PAGE_SIZE 0x1000ULL

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) idtr_t;

typedef struct {
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
} interrupt_frame_t;

typedef struct {
    uint32_t gsi_base;
    uint32_t entries;
} ioapic_route_t;

typedef struct {
    ioapic_route_t ioapics[8];
    uint32_t ioapic_count;
    uint32_t keyboard_gsi;
} madt_route_t;

static volatile uint32_t ring_head;
static volatile uint32_t ring_tail;
static char ring[KBD_RING_SIZE];
static bool left_shift_down;
static bool right_shift_down;
static bool caps_lock;
static bool extended_scancode;
static bool irq_registered;
static bool controller_available;

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void irq_restore(uint64_t flags) {
    if ((flags & (1ULL << 9)) != 0) {
        __asm__ volatile ("sti" : : : "memory");
    }
}

static bool i8042_wait_input_empty(void) {
    for (uint32_t timeout = I8042_TIMEOUT; timeout != 0; --timeout) {
        if ((inb(I8042_STATUS) & 0x02U) == 0) {
            return true;
        }
        __asm__ volatile ("pause");
    }
    return false;
}

static bool i8042_wait_output_full(void) {
    for (uint32_t timeout = I8042_TIMEOUT; timeout != 0; --timeout) {
        if ((inb(I8042_STATUS) & 0x01U) != 0) {
            return true;
        }
        __asm__ volatile ("pause");
    }
    return false;
}

static bool i8042_write_command(uint8_t command) {
    if (!i8042_wait_input_empty()) {
        return false;
    }
    outb(I8042_COMMAND, command);
    return true;
}

static bool i8042_write_data(uint8_t value) {
    if (!i8042_wait_input_empty()) {
        return false;
    }
    outb(I8042_DATA, value);
    return true;
}

static bool i8042_read_data(uint8_t *value) {
    if (!i8042_wait_output_full()) {
        return false;
    }
    *value = inb(I8042_DATA);
    return true;
}

static void i8042_flush_output(void) {
    for (uint32_t count = 0; count < 32U &&
         (inb(I8042_STATUS) & 0x01U) != 0; ++count) {
        (void)inb(I8042_DATA);
    }
}

static bool i8042_init(void) {
    uint8_t config;
    uint8_t response;

    if (!i8042_write_command(0xADU) || !i8042_write_command(0xA7U)) {
        return false;
    }
    i8042_flush_output();
    if (!i8042_write_command(0xAAU) ||
        !i8042_read_data(&response) || response != 0x55U ||
        !i8042_write_command(0xADU) || !i8042_write_command(0xA7U) ||
        !i8042_write_command(0x20U) || !i8042_read_data(&config)) {
        return false;
    }

    config = (uint8_t)((config & ~0x03U) | 0x40U);
    if (!i8042_write_command(0x60U) || !i8042_write_data(config) ||
        !i8042_write_command(0xABU) ||
        !i8042_read_data(&response) || response != 0x00U ||
        !i8042_write_command(0xAEU)) {
        return false;
    }

    config = (uint8_t)((config & ~(1U << 4)) | 0x01U);
    if (!i8042_write_command(0x60U) || !i8042_write_data(config)) {
        return false;
    }
    i8042_flush_output();
    return true;
}

static void ring_push(char character) {
    uint32_t head = __atomic_load_n(&ring_head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
    uint32_t next = (head + 1U) & KBD_RING_MASK;
    if (next != tail) {
        ring[head] = character;
        __atomic_store_n(&ring_head, next, __ATOMIC_RELEASE);
    }
}

static char unshifted_character(uint8_t code) {
    static const char keys[0x59] = {
        [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
        [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
        [0x0A] = '9', [0x0B] = '0', [0x0C] = '-', [0x0D] = '=',
        [0x0E] = '\b', [0x0F] = '\t',
        [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
        [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
        [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
        [0x1C] = '\n',
        [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
        [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
        [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
        [0x2B] = '\\',
        [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
        [0x30] = 'b', [0x31] = 'n', [0x32] = 'm', [0x33] = ',',
        [0x34] = '.', [0x35] = '/', [0x39] = ' '
    };
    return code < sizeof(keys) ? keys[code] : '\0';
}

static char shifted_character(uint8_t code, char character) {
    if (character >= 'a' && character <= 'z') {
        return (char)(character - ('a' - 'A'));
    }
    switch (code) {
    case 0x02: return '!';
    case 0x03: return '@';
    case 0x04: return '#';
    case 0x05: return '$';
    case 0x06: return '%';
    case 0x07: return '^';
    case 0x08: return '&';
    case 0x09: return '*';
    case 0x0A: return '(';
    case 0x0B: return ')';
    case 0x0C: return '_';
    case 0x0D: return '+';
    case 0x1A: return '{';
    case 0x1B: return '}';
    case 0x27: return ':';
    case 0x28: return '"';
    case 0x29: return '~';
    case 0x2B: return '|';
    case 0x33: return '<';
    case 0x34: return '>';
    case 0x35: return '?';
    default: return character;
    }
}

static void decode_scancode(uint8_t scancode) {
    if (scancode == 0xE0U) {
        extended_scancode = true;
        return;
    }
    if (extended_scancode) {
        extended_scancode = false;
        return;
    }

    uint8_t code = scancode & 0x7FU;
    bool released = (scancode & 0x80U) != 0;
    if (code == 0x2AU) {
        left_shift_down = !released;
        return;
    }
    if (code == 0x36U) {
        right_shift_down = !released;
        return;
    }
    if (code == 0x3AU) {
        if (!released) {
            caps_lock = !caps_lock;
        }
        return;
    }
    if (released) {
        return;
    }

    bool shift_down = left_shift_down || right_shift_down;
    char character = unshifted_character(code);
    if (character >= 'a' && character <= 'z') {
        if (shift_down != caps_lock) {
            character = shifted_character(code, character);
        }
    } else if (shift_down) {
        character = shifted_character(code, character);
    }
    if (character != '\0') {
        ring_push(character);
    }
}

static void lapic_eoi(void) {
    volatile uint32_t *lapic = (volatile uint32_t *)(uintptr_t)M6_MMIO_BASE;
    lapic[0x0B0U / sizeof(uint32_t)] = 0;
}

__attribute__((interrupt))
static void keyboard_interrupt_handler(interrupt_frame_t *frame) {
    (void)frame;
    uint8_t status = inb(I8042_STATUS);
    if ((status & 0x01U) != 0) {
        if ((status & 0xC0U) == 0) {
            decode_scancode(inb(I8042_DATA));
        } else {
            (void)inb(I8042_DATA);
        }
    }
    lapic_eoi();
}

static bool install_keyboard_gate(void) {
    idtr_t idtr;
    __asm__ volatile ("sidt %0" : "=m"(idtr));
    size_t gate_end = ((size_t)KBD_VECTOR + 1U) * sizeof(idt_entry_t);
    if (idtr.base == 0 || (size_t)idtr.limit + 1U < gate_end) {
        return false;
    }

    uint64_t flags = irq_save();
    idt_entry_t *idt = (idt_entry_t *)(uintptr_t)idtr.base;
    uintptr_t handler = (uintptr_t)keyboard_interrupt_handler;
    idt_entry_t *gate = &idt[KBD_VECTOR];
    gate->offset_low = (uint16_t)handler;
    gate->selector = idt[3].selector;
    gate->ist = 0;
    gate->type_attributes = 0x8EU;
    gate->offset_mid = (uint16_t)(handler >> 16);
    gate->offset_high = (uint32_t)(handler >> 32);
    gate->reserved = 0;
    irq_restore(flags);
    return gate->selector != 0 && gate->type_attributes == 0x8EU &&
           gate->offset_low == (uint16_t)handler &&
           gate->offset_mid == (uint16_t)(handler >> 16) &&
           gate->offset_high == (uint32_t)(handler >> 32);
}

static uint32_t read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static uint64_t read_u64(const uint8_t *bytes) {
    return (uint64_t)read_u32(bytes) | ((uint64_t)read_u32(bytes + 4) << 32);
}

static uint8_t *physical_pointer(uint64_t address) {
    if (address >= 0xFFFF800000000000ULL) {
        return (uint8_t *)(uintptr_t)address;
    }
    return (uint8_t *)(uintptr_t)vmm_phys_to_hhdm(address);
}

static bool signature_is(const uint8_t *table, const char *signature,
                         size_t length) {
    for (size_t i = 0; i < length; ++i) {
        if (table[i] != (uint8_t)signature[i]) {
            return false;
        }
    }
    return true;
}

static bool find_madt(uint64_t rsdp_address, uint8_t **madt_out) {
    uint8_t *rsdp = physical_pointer(rsdp_address);
    if (rsdp == NULL || !signature_is(rsdp, "RSD PTR ", 8)) {
        return false;
    }
    bool xsdt = rsdp[15] >= 2U && read_u32(rsdp + 20) >= 36U &&
                read_u64(rsdp + 24) != 0;
    uint64_t root_address = xsdt ? read_u64(rsdp + 24) : read_u32(rsdp + 16);
    if (root_address == 0) {
        return false;
    }
    uint8_t *root = physical_pointer(root_address);
    if (root == NULL || read_u32(root + 4) < 36U ||
        !signature_is(root, xsdt ? "XSDT" : "RSDT", 4)) {
        return false;
    }
    uint32_t root_length = read_u32(root + 4);
    uint32_t entry_size = xsdt ? 8U : 4U;
    if (root_length > 0x100000U || (root_length - 36U) % entry_size != 0) {
        return false;
    }

    for (uint32_t offset = 36U; offset < root_length; offset += entry_size) {
        uint64_t address = xsdt ? read_u64(root + offset) :
                                  read_u32(root + offset);
        if (address == 0) {
            continue;
        }
        uint8_t *table = physical_pointer(address);
        if (table != NULL && signature_is(table, "APIC", 4) &&
            read_u32(table + 4) >= 44U && read_u32(table + 4) <= 0x100000U) {
            *madt_out = table;
            return true;
        }
    }
    return false;
}

static bool get_irq1_route(uint64_t rsdp_address, madt_route_t *route) {
    uint8_t *madt;
    if (!find_madt(rsdp_address, &madt)) {
        return false;
    }
    uint32_t length = read_u32(madt + 4);
    uint32_t offset = 44U;
    route->ioapic_count = 0;
    route->keyboard_gsi = 1U;
    while (offset + 2U <= length) {
        uint8_t type = madt[offset];
        uint8_t entry_length = madt[offset + 1U];
        if (entry_length < 2U || offset + entry_length > length) {
            return false;
        }
        if (type == 1U && entry_length >= 12U &&
            route->ioapic_count < 8U) {
            ioapic_route_t *io = &route->ioapics[route->ioapic_count++];
            io->gsi_base = read_u32(madt + offset + 8U);
            uint32_t index = route->ioapic_count;
            volatile uint32_t *registers = (volatile uint32_t *)(uintptr_t)
                (M6_MMIO_BASE + IOAPIC_PAGE_SIZE * index);
            registers[0] = 1U;
            io->entries = ((registers[4] >> 16) & 0xFFU) + 1U;
        } else if (type == 2U && entry_length >= 10U &&
                   madt[offset + 2U] == 0U && madt[offset + 3U] == 1U) {
            route->keyboard_gsi = read_u32(madt + offset + 4U);
        }
        offset += entry_length;
    }
    return offset == length && route->ioapic_count != 0;
}

static bool unmask_irq1(const madt_route_t *route) {
    for (uint32_t i = 0; i < route->ioapic_count; ++i) {
        const ioapic_route_t *io = &route->ioapics[i];
        if (route->keyboard_gsi < io->gsi_base ||
            route->keyboard_gsi - io->gsi_base >= io->entries) {
            continue;
        }
        uint32_t pin = route->keyboard_gsi - io->gsi_base;
        volatile uint32_t *registers = (volatile uint32_t *)(uintptr_t)
            (M6_MMIO_BASE + IOAPIC_PAGE_SIZE * (i + 1U));
        uint8_t low_register = (uint8_t)(0x10U + pin * 2U);
        registers[0] = low_register;
        uint32_t low = registers[4];
        if ((low & 0xFFU) != KBD_VECTOR) {
            return false;
        }
        registers[0] = low_register;
        registers[4] = low & ~(1U << 16);
        registers[0] = low_register;
        return (registers[4] & (1U << 16)) == 0;
    }
    return false;
}

bool kbd_init(uint64_t rsdp_address) {
    irq_registered = false;
    controller_available = false;

    if (!install_keyboard_gate()) {
        return false;
    }

    controller_available = i8042_init();
    madt_route_t route;
    if (!get_irq1_route(rsdp_address, &route) ||
        !m6_ioapic_set_redirection(1U, KBD_VECTOR,
            (uint8_t)(((volatile uint32_t *)(uintptr_t)M6_MMIO_BASE)
                [0x020U / sizeof(uint32_t)] >> 24)) ||
        !unmask_irq1(&route)) {
        return false;
    }
    irq_registered = true;
    return true;
}

bool kbd_controller_present(void) {
    return controller_available;
}

int kbd_try_getc(void) {
    uint64_t flags = irq_save();
    uint32_t tail = __atomic_load_n(&ring_tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE);
    if (tail == head) {
        irq_restore(flags);
        return -1;
    }
    char character = ring[tail];
    __atomic_store_n(&ring_tail, (tail + 1U) & KBD_RING_MASK,
                     __ATOMIC_RELEASE);
    irq_restore(flags);
    return (unsigned char)character;
}

char kbd_getc(void) {
    for (;;) {
        uint64_t flags = irq_save();
        uint32_t tail = __atomic_load_n(&ring_tail, __ATOMIC_RELAXED);
        uint32_t head = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE);
        if (tail != head) {
            char character = ring[tail];
            __atomic_store_n(&ring_tail, (tail + 1U) & KBD_RING_MASK,
                             __ATOMIC_RELEASE);
            irq_restore(flags);
            return character;
        }
        if ((flags & (1ULL << 9)) != 0) {
            __asm__ volatile ("sti; hlt" : : : "memory");
        } else {
            irq_restore(flags);
            __asm__ volatile ("pause");
        }
    }
}

bool kbd_self_test(void) {
    if (!irq_registered) {
        return false;
    }
    uint64_t flags = irq_save();
    __atomic_store_n(&ring_head, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&ring_tail, 0, __ATOMIC_RELAXED);
    left_shift_down = false;
    right_shift_down = false;
    caps_lock = false;
    extended_scancode = false;

    decode_scancode(0x2AU);
    decode_scancode(0x1EU);
    decode_scancode(0xAAU);
    decode_scancode(0x3AU);
    decode_scancode(0xBAU);
    decode_scancode(0x1EU);
    decode_scancode(0x9EU);
    decode_scancode(0xE0U);
    decode_scancode(0x48U);
    decode_scancode(0x1CU);
    decode_scancode(0x0EU);
    decode_scancode(0x0FU);

    bool passed = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE) == 5U &&
                  ring[0] == 'A' && ring[1] == 'A' &&
                  ring[2] == '\n' && ring[3] == '\b' &&
                  ring[4] == '\t';
    bool roundtrip = passed && kbd_try_getc() == 'A' &&
                     kbd_try_getc() == 'A' &&
                     kbd_try_getc() == '\n' && kbd_try_getc() == '\b' &&
                     kbd_try_getc() == '\t' && kbd_try_getc() == -1;
    irq_restore(flags);
    return roundtrip;
}
