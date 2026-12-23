#ifndef KERNEL_VMM_H
#define KERNEL_VMM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VMM_PAGE_SIZE 4096ULL
#define VMM_PAGE_PRESENT 0x001ULL
#define VMM_PAGE_WRITABLE 0x002ULL
#define VMM_PAGE_WRITE_THROUGH 0x008ULL
#define VMM_PAGE_CACHE_DISABLE 0x010ULL

bool vmm_init(void);
void vmm_switch_to_kernel_cr3(void);
uint64_t vmm_phys_to_hhdm(uint64_t physical_address);
bool vmm_map_page(uint64_t virtual_address, uint64_t physical_address, uint64_t flags);
uint64_t vmm_unmap_page(uint64_t virtual_address);
bool vmm_map_mmio_uc(uint64_t virtual_address, uint64_t physical_address, size_t length);
bool vmm_map_identity_4k(uint64_t physical_address);
bool vmm_unmap_identity_4k(uint64_t physical_address);

#endif
