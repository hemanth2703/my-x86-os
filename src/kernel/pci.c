#include "kernel/pci.h"
#include "kernel/vmm.h"

#define PCI_CONFIG_ADDRESS 0xCF8U
#define PCI_CONFIG_DATA 0xCFCU
#define PCI_COMMAND 0x04U
#define PCI_STATUS 0x06U
#define PCI_HEADER_TYPE 0x0EU
#define PCI_CAP_PTR 0x34U
#define PCI_COMMAND_IO 0x0001U
#define PCI_COMMAND_MEMORY 0x0002U
#define PCI_COMMAND_MASTER 0x0004U
#define PCI_STATUS_CAP_LIST 0x0010U
#define PCI_MAX_ECAM_SEGMENTS 8U
#define PCI_ECAM_VIRTUAL_BASE 0xFFFF900000000000ULL
#define PCI_ECAM_BUS_SIZE 0x100000ULL
#define PCI_ECAM_OFFSET(bus, device, function, offset) \
    ((((uint64_t)(bus) << 20U) | ((uint64_t)(device) << 15U) | \
      ((uint64_t)(function) << 12U) | ((offset) & 0xFFC)))

typedef struct pci_segment {
    uint64_t ecam_phys;
    uint64_t ecam_base;
    uint16_t segment;
    uint8_t bus_start;
    uint8_t bus_end;
} pci_segment_t;

static pci_device_t pci_devices[PCI_MAX_DEVICES];
static pci_segment_t pci_segments[PCI_MAX_ECAM_SEGMENTS];
static uint32_t pci_device_count_value;
static uint32_t pci_segment_count;
static bool pci_use_ecam;

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint32_t inl(uint16_t port) {
    uint32_t value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outl(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static bool table_signature(const uint8_t *address, const char signature[4]) {
    return address[0] == (uint8_t)signature[0] &&
           address[1] == (uint8_t)signature[1] &&
           address[2] == (uint8_t)signature[2] &&
           address[3] == (uint8_t)signature[3];
}

static uint64_t acpi_to_hhdm(uint64_t address) {
    if (address >= 0xFFFF800000000000ULL) {
        return address;
    }
    uint64_t mapped = vmm_phys_to_hhdm(address);
    return mapped != 0 ? mapped : address;
}

static uint32_t acpi_table_length(const uint8_t *table) {
    return (uint32_t)table[4] | ((uint32_t)table[5] << 8U) |
           ((uint32_t)table[6] << 16U) | ((uint32_t)table[7] << 24U);
}

static uint32_t pci_legacy_read32(uint8_t bus, uint8_t device,
                                  uint8_t function, uint8_t offset) {
    uint32_t address = 0x80000000U |
                       ((uint32_t)bus << 16U) |
                       ((uint32_t)device << 11U) |
                       ((uint32_t)function << 8U) |
                       ((uint32_t)(offset & 0xFCU));
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_legacy_write32(uint8_t bus, uint8_t device,
                               uint8_t function, uint8_t offset,
                               uint32_t value) {
    uint32_t address = 0x80000000U |
                       ((uint32_t)bus << 16U) |
                       ((uint32_t)device << 11U) |
                       ((uint32_t)function << 8U) |
                       ((uint32_t)(offset & 0xFCU));
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

uint32_t pci_read_config32(const pci_device_t *device, uint8_t offset) {
    if (device->ecam_base != 0) {
        volatile uint32_t *address =
            (volatile uint32_t *)(uintptr_t)
            (device->ecam_base +
             PCI_ECAM_OFFSET(device->bus, device->device,
                             device->function, offset));
        return *address;
    }
    return pci_legacy_read32(device->bus, device->device,
                             device->function, offset);
}

uint16_t pci_read_config16(const pci_device_t *device, uint8_t offset) {
    if (device->ecam_base != 0) {
        volatile uint16_t *address =
            (volatile uint16_t *)(uintptr_t)
            (device->ecam_base +
             PCI_ECAM_OFFSET(device->bus, device->device,
                             device->function, offset));
        return *address;
    }
    uint32_t value = pci_legacy_read32(device->bus, device->device,
                                       device->function, offset);
    return (uint16_t)(value >> ((offset & 2U) * 8U));
}

void pci_write_config32(pci_device_t *device, uint8_t offset,
                        uint32_t value) {
    if (device->ecam_base != 0) {
        volatile uint32_t *address =
            (volatile uint32_t *)(uintptr_t)
            (device->ecam_base +
             PCI_ECAM_OFFSET(device->bus, device->device,
                             device->function, offset));
        *address = value;
        return;
    }
    pci_legacy_write32(device->bus, device->device,
                       device->function, offset, value);
}

void pci_write_config16(pci_device_t *device, uint8_t offset,
                        uint16_t value) {
    if (device->ecam_base != 0) {
        volatile uint16_t *address =
            (volatile uint16_t *)(uintptr_t)
            (device->ecam_base +
             PCI_ECAM_OFFSET(device->bus, device->device,
                             device->function, offset));
        *address = value;
        return;
    }
    uint32_t original = pci_legacy_read32(device->bus, device->device,
                                          device->function, offset);
    uint32_t shift = (offset & 2U) * 8U;
    uint32_t mask = 0xFFFFU << shift;
    uint32_t updated = (original & ~mask) | ((uint32_t)value << shift);
    pci_legacy_write32(device->bus, device->device,
                       device->function, offset & 0xFCU, updated);
}

static void pci_decode_bar(pci_device_t *device, uint8_t index) {
    if (device->header_type & 0x01U && index >= 2U) {
        return;
    }
    uint8_t offset = (uint8_t)(0x10U + index * 4U);
    if (offset >= 0x28U) {
        return;
    }
    uint32_t original = pci_read_config32(device, offset);
    pci_bar_t *bar = &device->bar[index];
    bar->address = 0;
    bar->size = 0;
    bar->io = false;
    bar->prefetchable = false;
    if (original == 0) {
        return;
    }
    if ((original & 1U) != 0U) {
        bar->io = true;
        bar->address = (uint64_t)(original & 0xFFFFFFFCU);
        pci_write_config32(device, offset, 0xFFFFFFFFU);
        uint32_t size = pci_read_config32(device, offset);
        pci_write_config32(device, offset, original);
        size = size & 0xFFFFFFFCU;
        bar->size = size != 0 ? (uint64_t)((~size) + 1U) : 0;
        return;
    }
    bar->prefetchable = (original & 0x8U) != 0;
    if ((original & 0x6U) == 0x4U) {
        uint32_t high = pci_read_config32(device, (uint8_t)(offset + 4U));
        bar->address = ((uint64_t)high << 32U) | (uint64_t)(original & 0xFFFFFFF0U);
        pci_write_config32(device, offset, 0xFFFFFFFFU);
        pci_write_config32(device, (uint8_t)(offset + 4U), 0xFFFFFFFFU);
        uint32_t low = pci_read_config32(device, offset);
        uint32_t high_size = pci_read_config32(device, (uint8_t)(offset + 4U));
        pci_write_config32(device, (uint8_t)(offset + 4U), high);
        pci_write_config32(device, offset, original);
        uint64_t size = ((uint64_t)high_size << 32U) |
                        (uint64_t)(low & 0xFFFFFFF0U);
        bar->size = size != 0 ? (~size) + 1U : 0;
    } else {
        bar->address = (uint64_t)(original & 0xFFFFFFF0U);
        pci_write_config32(device, offset, 0xFFFFFFFFU);
        uint32_t size = pci_read_config32(device, offset);
        pci_write_config32(device, offset, original);
        size &= 0xFFFFFFF0U;
        bar->size = size != 0 ? (uint64_t)((~size) + 1U) : 0;
    }
}

static bool pci_add_device(uint8_t bus, uint8_t device, uint8_t function,
                           uint64_t ecam_base) {
    if (pci_device_count_value >= PCI_MAX_DEVICES) {
        return false;
    }
    pci_device_t probe;
    probe.bus = bus;
    probe.device = device;
    probe.function = function;
    probe.ecam_base = ecam_base;
    uint32_t id = pci_read_config32(&probe, 0x00U);
    uint16_t vendor = (uint16_t)(id & 0xFFFFU);
    if (vendor == 0xFFFFU) {
        return false;
    }
    uint32_t class_value = pci_read_config32(&probe, 0x08U);
    uint32_t header_value = pci_read_config32(&probe, 0x0CU);
    pci_device_t *stored = &pci_devices[pci_device_count_value++];
    *stored = probe;
    stored->vendor_id = vendor;
    stored->device_id = (uint16_t)(id >> 16U);
    stored->class_code = (uint8_t)(class_value >> 24U);
    stored->subclass = (uint8_t)(class_value >> 16U);
    stored->prog_if = (uint8_t)(class_value >> 8U);
    stored->header_type = (uint8_t)(header_value >> 16U);
    stored->cap_pointer = (uint8_t)(pci_read_config32(stored, 0x34U) & 0xFFU);
    for (uint32_t i = 0; i < 6U; ++i) {
        stored->bar[i].address = 0;
        stored->bar[i].size = 0;
        stored->bar[i].io = false;
        stored->bar[i].prefetchable = false;
    }
    uint32_t bar_count = (stored->header_type & 0x7FU) == 0U ? 6U :
                         ((stored->header_type & 0x7FU) == 1U ? 2U : 0U);
    for (uint32_t i = 0; i < bar_count; ++i) {
        pci_decode_bar(stored, (uint8_t)i);
    }
    pci_enable_device(stored);
    return true;
}

static bool pci_scan_legacy_bus(uint8_t bus, uint8_t *visited,
                                uint32_t depth) {
    if (depth > 8U || visited[bus] != 0U) {
        return true;
    }
    visited[bus] = 1U;
    bool secondary_found = false;
    for (uint32_t device = 0; device < 32U; ++device) {
        pci_device_t probe;
        probe.bus = bus;
        probe.device = (uint8_t)device;
        probe.function = 0;
        probe.ecam_base = 0;
        uint32_t id = pci_read_config32(&probe, 0);
        if ((uint16_t)(id & 0xFFFFU) == 0xFFFFU) {
            continue;
        }
        uint32_t header = pci_read_config32(&probe, 0x0CU);
        bool multifunction = ((header >> 16U) & 0x80U) != 0U;
        uint32_t function_count = multifunction ? 8U : 1U;
        for (uint32_t function = 0; function < function_count; ++function) {
            if (pci_add_device(bus, (uint8_t)device,
                               (uint8_t)function, 0)) {
                pci_device_t *stored =
                    &pci_devices[pci_device_count_value - 1U];
                if ((stored->header_type & 0x7FU) == 1U) {
                    uint32_t bridge =
                        pci_read_config32(stored, 0x18U);
                    uint8_t secondary = (uint8_t)(bridge >> 8U);
                    if (secondary != 0U &&
                        secondary != bus) {
                        secondary_found = true;
                        pci_scan_legacy_bus(secondary, visited, depth + 1U);
                    }
                }
            }
        }
    }
    (void)secondary_found;
    return true;
}

static bool pci_parse_mcfg(uint64_t rsdp_address) {
    if (rsdp_address == 0) {
        return false;
    }
    uint64_t rsdp = acpi_to_hhdm(rsdp_address);
    const uint8_t *rsdp_bytes = (const uint8_t *)(uintptr_t)rsdp;
    if (!table_signature(rsdp_bytes, "RSD ") &&
        rsdp_bytes[0] != 'R') {
        return false;
    }
    uint32_t rsdt_physical = 0;
    uint64_t xsdt_physical = 0;
    rsdt_physical = (uint32_t)((const uint32_t *)(uintptr_t)
                               (rsdp + 16U))[0];
    if (rsdp_bytes[15] >= 2U) {
        xsdt_physical =
            *(const uint64_t *)(uintptr_t)(rsdp + 24U);
    }
    uint64_t table_address =
        xsdt_physical != 0 ? acpi_to_hhdm(xsdt_physical) :
                             acpi_to_hhdm(rsdt_physical);
    const uint8_t *root = (const uint8_t *)(uintptr_t)table_address;
    if (!table_signature(root, "XSDT") &&
        !table_signature(root, "RSDT")) {
        return false;
    }
    uint32_t root_length = acpi_table_length(root);
    if (root_length < 36U) {
        return false;
    }
    uint32_t entry_size = table_signature(root, "XSDT") ? 8U : 4U;
    bool found = false;
    for (uint32_t offset = 36U;
         offset + entry_size <= root_length;
         offset += entry_size) {
        uint64_t physical =
            entry_size == 8U ?
            *(const uint64_t *)(uintptr_t)(table_address + offset) :
            (uint64_t)*(const uint32_t *)(uintptr_t)(table_address + offset);
        uint64_t table = acpi_to_hhdm(physical);
        const uint8_t *header = (const uint8_t *)(uintptr_t)table;
        if (!table_signature(header, "MCFG")) {
            continue;
        }
        uint32_t length = acpi_table_length(header);
        if (length < 60U) {
            continue;
        }
        for (uint32_t entry = 44U;
             entry + 16U <= length &&
             pci_segment_count < PCI_MAX_ECAM_SEGMENTS;
             entry += 16U) {
            const uint8_t *record = header + entry;
            uint64_t ecam_phys =
                *(const uint64_t *)(uintptr_t)(record);
            uint16_t segment =
                (uint16_t)(record[8] | ((uint16_t)record[9] << 8U));
            uint8_t bus_start = record[10];
            uint8_t bus_end = record[11];
            uint32_t bus_count = (uint32_t)(bus_end - bus_start) + 1U;
            size_t map_length =
                (size_t)bus_count * (size_t)PCI_ECAM_BUS_SIZE;
            uint64_t virtual_base =
                PCI_ECAM_VIRTUAL_BASE +
                (uint64_t)pci_segment_count * 0x10000000ULL;
            if (vmm_map_mmio_uc(virtual_base, ecam_phys, map_length)) {
                pci_segment_t *segment_data =
                    &pci_segments[pci_segment_count++];
                segment_data->ecam_phys = ecam_phys;
                segment_data->ecam_base = virtual_base;
                segment_data->segment = segment;
                segment_data->bus_start = bus_start;
                segment_data->bus_end = bus_end;
                found = true;
            }
        }
    }
    return found;
}

static void pci_scan_ecam(void) {
    for (uint32_t segment = 0;
         segment < pci_segment_count;
         ++segment) {
        pci_segment_t *range = &pci_segments[segment];
        for (uint32_t bus = range->bus_start;
             bus <= range->bus_end;
             ++bus) {
            for (uint32_t device = 0; device < 32U; ++device) {
                uint32_t function_count = 1U;
                pci_device_t probe;
                probe.bus = (uint8_t)bus;
                probe.device = (uint8_t)device;
                probe.function = 0;
                probe.ecam_base =
                    range->ecam_base -
                    ((uint64_t)range->bus_start << 20U);
                uint32_t id = pci_read_config32(&probe, 0);
                if ((uint16_t)(id & 0xFFFFU) == 0xFFFFU) {
                    continue;
                }
                uint32_t header = pci_read_config32(&probe, 0x0CU);
                if ((header & 0x00800000U) != 0U) {
                    function_count = 8U;
                }
                for (uint32_t function = 0;
                     function < function_count;
                     ++function) {
                    pci_add_device((uint8_t)bus,
                                   (uint8_t)device,
                                   (uint8_t)function,
                                   probe.ecam_base);
                }
            }
        }
    }
}

bool pci_init(uint64_t rsdp_address, uint64_t ecam_hint) {
    pci_device_count_value = 0;
    pci_segment_count = 0;
    pci_use_ecam = false;

    bool mapped = pci_parse_mcfg(rsdp_address);
    if (!mapped && ecam_hint != 0) {
        uint64_t virtual_base = PCI_ECAM_VIRTUAL_BASE;
        if (vmm_map_mmio_uc(virtual_base, ecam_hint,
                            256U * (size_t)PCI_ECAM_BUS_SIZE)) {
            pci_segment_t *range = &pci_segments[pci_segment_count++];
            range->ecam_phys = ecam_hint;
            range->ecam_base = virtual_base;
            range->segment = 0;
            range->bus_start = 0;
            range->bus_end = 255;
            mapped = true;
        }
    }
    if (mapped) {
        pci_use_ecam = true;
        pci_scan_ecam();
    } else {
        uint8_t visited[256];
        for (uint32_t i = 0; i < 256U; ++i) {
            visited[i] = 0;
        }
        pci_scan_legacy_bus(0, visited, 0);
    }
    return true;
}

uint32_t pci_device_count(void) {
    return pci_device_count_value;
}

const pci_device_t *pci_list_devices(void) {
    return pci_devices;
}

const pci_device_t *pci_find_class(uint8_t class_code,
                                   uint8_t subclass,
                                   uint8_t prog_if) {
    for (uint32_t i = 0; i < pci_device_count_value; ++i) {
        const pci_device_t *device = &pci_devices[i];
        if (device->class_code == class_code &&
            device->subclass == subclass &&
            (prog_if == 0xFFU || device->prog_if == prog_if)) {
            return device;
        }
    }
    return NULL;
}

bool pci_enable_device(pci_device_t *device) {
    uint16_t command = pci_read_config16(device, PCI_COMMAND);
    command |= PCI_COMMAND_MASTER;
    for (uint32_t i = 0; i < 6U; ++i) {
        if (device->bar[i].size != 0) {
            if (device->bar[i].io) {
                command |= PCI_COMMAND_IO;
            } else {
                command |= PCI_COMMAND_MEMORY;
            }
        }
    }
    pci_write_config16(device, PCI_COMMAND, command);
    return (pci_read_config16(device, PCI_COMMAND) & PCI_COMMAND_MASTER) != 0;
}

uint8_t pci_find_capability(const pci_device_t *device,
                            uint8_t capability_id) {
    if (device == NULL) {
        return 0;
    }
    uint32_t status = pci_read_config32(device, PCI_STATUS);
    if ((status & PCI_STATUS_CAP_LIST) == 0U ||
        (device->header_type & 0x7FU) > 2U) {
        return 0;
    }
    uint8_t offset = device->cap_pointer;
    for (uint32_t i = 0; i < 48U && offset != 0U; ++i) {
        if ((offset & 3U) != 0U) {
            break;
        }
        pci_device_t *mutable = (pci_device_t *)(uintptr_t)device;
        uint16_t capability = pci_read_config16(mutable, offset);
        if ((uint8_t)(capability & 0xFFU) == capability_id) {
            return offset;
        }
        offset = (uint8_t)(capability >> 8U);
    }
    return 0;
}

uint8_t pci_traverse_capabilities(const pci_device_t *device,
                                  uint8_t *buffer,
                                  uint8_t buffer_size) {
    if (device == NULL || buffer == NULL || buffer_size == 0U) {
        return 0;
    }
    uint32_t status = pci_read_config32(device, PCI_STATUS);
    if ((status & PCI_STATUS_CAP_LIST) == 0U ||
        (device->header_type & 0x7FU) > 2U) {
        return 0;
    }
    uint8_t offset = device->cap_pointer;
    uint8_t count = 0;
    for (uint32_t i = 0;
         i < 48U && offset != 0U && count < buffer_size;
         ++i) {
        if ((offset & 3U) != 0U) {
            break;
        }
        pci_device_t *mutable = (pci_device_t *)(uintptr_t)device;
        uint16_t capability = pci_read_config16(mutable, offset);
        buffer[count++] = (uint8_t)(capability & 0xFFU);
        offset = (uint8_t)(capability >> 8U);
    }
    return count;
}
