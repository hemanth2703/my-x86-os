#ifndef KERNEL_PCI_H
#define KERNEL_PCI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCI_MAX_DEVICES 256U
#define PCI_CAP_MSI 0x05U
#define PCI_CAP_MSIX 0x11U

typedef struct pci_bar {
    uint64_t address;
    uint64_t size;
    bool io;
    bool prefetchable;
} pci_bar_t;

typedef struct pci_device {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t header_type;
    uint8_t cap_pointer;
    pci_bar_t bar[6];
    uint64_t ecam_base;
} pci_device_t;

bool pci_init(uint64_t rsdp_address, uint64_t ecam_hint);
uint32_t pci_device_count(void);
const pci_device_t *pci_list_devices(void);
const pci_device_t *pci_find_class(uint8_t class_code,
                                   uint8_t subclass,
                                   uint8_t prog_if);
uint16_t pci_read_config16(const pci_device_t *device, uint8_t offset);
uint32_t pci_read_config32(const pci_device_t *device, uint8_t offset);
void pci_write_config16(pci_device_t *device, uint8_t offset, uint16_t value);
void pci_write_config32(pci_device_t *device, uint8_t offset, uint32_t value);
bool pci_enable_device(pci_device_t *device);
uint8_t pci_find_capability(const pci_device_t *device, uint8_t capability_id);
uint8_t pci_traverse_capabilities(const pci_device_t *device,
                                  uint8_t *buffer,
                                  uint8_t buffer_size);

#endif
