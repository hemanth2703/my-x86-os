#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kernel/pmm.h"
#include "kernel/vmm.h"

#define HHDM_BASE 0xffff800000000000ULL
#define HHDM_PML4_INDEX 256U
#define PAGE_ADDRESS_MASK 0x000ffffffffff000ULL
#define PAGE_LARGE 0x080ULL
#define PAGE_SIZE_2M 0x200000ULL
#define PAGE_SIZE_1G 0x40000000ULL
#define PML4_ENTRIES 512U

static uint64_t kernel_pml4;
static bool kernel_cr3_active;

static inline uint64_t read_cr3(void) {
    uint64_t value;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(value));
    return value;
}

static inline void write_cr3(uint64_t value) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(value) : "memory");
}

static inline uint64_t *table_pointer(uint64_t physical_address) {
    uint64_t address = physical_address & PAGE_ADDRESS_MASK;
    if (kernel_cr3_active) {
        return (uint64_t *)(uintptr_t)vmm_phys_to_hhdm(address);
    }
    return (uint64_t *)(uintptr_t)address;
}

static uint64_t allocate_table(void) {
    uint64_t physical_address = pmm_alloc_frame_below_4g();
    if (physical_address == 0 || physical_address >= 0x100000000ULL) {
        if (physical_address != 0) {
            (void)pmm_free_frame(physical_address);
        }
        return 0;
    }
    uint64_t *table = table_pointer(physical_address);
    for (size_t i = 0; i < PML4_ENTRIES; ++i) {
        table[i] = 0;
    }
    return physical_address;
}

static bool ensure_hhdm(void) {
    uint64_t pdpt_physical = allocate_table();
    if (pdpt_physical == 0) {
        return false;
    }
    uint64_t *pml4 = table_pointer(kernel_pml4);
    pml4[HHDM_PML4_INDEX] = pdpt_physical | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    uint64_t *pdpt = table_pointer(pdpt_physical);
    for (uint64_t pdpt_index = 0; pdpt_index < 4; ++pdpt_index) {
        uint64_t pd_physical = allocate_table();
        if (pd_physical == 0) {
            return false;
        }
        pdpt[pdpt_index] = pd_physical | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
        uint64_t *pd = table_pointer(pd_physical);
        for (uint64_t pd_index = 0; pd_index < PML4_ENTRIES; ++pd_index) {
            uint64_t physical_address = (pdpt_index * PML4_ENTRIES + pd_index) * PAGE_SIZE_2M;
            pd[pd_index] = physical_address | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | PAGE_LARGE;
        }
    }
    return true;
}

bool vmm_init(void) {
    uint64_t old_pml4_physical = read_cr3() & PAGE_ADDRESS_MASK;
    uint64_t new_pml4_physical = allocate_table();
    if (new_pml4_physical == 0) {
        return false;
    }
    uint64_t *old_pml4 = (uint64_t *)(uintptr_t)old_pml4_physical;
    uint64_t *new_pml4 = table_pointer(new_pml4_physical);
    for (size_t i = 0; i < PML4_ENTRIES; ++i) {
        new_pml4[i] = old_pml4[i];
    }
    kernel_pml4 = new_pml4_physical;
    if (!ensure_hhdm()) {
        (void)pmm_free_frame(new_pml4_physical);
        kernel_pml4 = 0;
        return false;
    }
    return true;
}

void vmm_switch_to_kernel_cr3(void) {
    if (kernel_pml4 == 0) {
        return;
    }
    write_cr3(kernel_pml4);
    kernel_cr3_active = true;
}

uint64_t vmm_phys_to_hhdm(uint64_t physical_address) {
    return HHDM_BASE + physical_address;
}

static bool split_1g_entry(uint64_t *entry) {
    uint64_t pd_physical = allocate_table();
    if (pd_physical == 0) {
        return false;
    }
    uint64_t base = *entry & 0x000fffffc0000000ULL;
    uint64_t flags = *entry & ~PAGE_ADDRESS_MASK;
    flags &= ~PAGE_LARGE;
    uint64_t *pd = table_pointer(pd_physical);
    for (uint64_t i = 0; i < PML4_ENTRIES; ++i) {
        pd[i] = (base + i * PAGE_SIZE_2M) | flags | PAGE_LARGE;
    }
    *entry = pd_physical | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    return true;
}

static bool split_2m_entry(uint64_t *entry) {
    uint64_t pt_physical = allocate_table();
    if (pt_physical == 0) {
        return false;
    }
    uint64_t base = *entry & 0x000fffffffe00000ULL;
    uint64_t flags = *entry & ~PAGE_ADDRESS_MASK;
    flags &= ~PAGE_LARGE;
    uint64_t *pt = table_pointer(pt_physical);
    for (uint64_t i = 0; i < PML4_ENTRIES; ++i) {
        pt[i] = (base + i * VMM_PAGE_SIZE) | flags;
    }
    *entry = pt_physical | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    return true;
}

static bool page_table_leaf(uint64_t virtual_address, bool create, uint64_t **leaf) {
    uint64_t *pml4 = table_pointer(kernel_pml4);
    uint64_t *entry = &pml4[(virtual_address >> 39) & 0x1ffU];
    if ((*entry & VMM_PAGE_PRESENT) == 0) {
        if (!create) {
            return false;
        }
        uint64_t next = allocate_table();
        if (next == 0) {
            return false;
        }
        *entry = next | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    }

    uint64_t *pdpt = table_pointer(*entry & PAGE_ADDRESS_MASK);
    entry = &pdpt[(virtual_address >> 30) & 0x1ffU];
    if ((*entry & VMM_PAGE_PRESENT) == 0) {
        if (!create) {
            return false;
        }
        uint64_t next = allocate_table();
        if (next == 0) {
            return false;
        }
        *entry = next | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    } else if ((*entry & PAGE_LARGE) != 0) {
        if (!split_1g_entry(entry)) {
            return false;
        }
    }

    uint64_t *pd = table_pointer(*entry & PAGE_ADDRESS_MASK);
    entry = &pd[(virtual_address >> 21) & 0x1ffU];
    if ((*entry & VMM_PAGE_PRESENT) == 0) {
        if (!create) {
            return false;
        }
        uint64_t next = allocate_table();
        if (next == 0) {
            return false;
        }
        *entry = next | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    } else if ((*entry & PAGE_LARGE) != 0) {
        if (!split_2m_entry(entry)) {
            return false;
        }
    }

    uint64_t *pt = table_pointer(*entry & PAGE_ADDRESS_MASK);
    *leaf = &pt[(virtual_address >> 12) & 0x1ffU];
    return true;
}

bool vmm_map_page(uint64_t virtual_address, uint64_t physical_address, uint64_t flags) {
    if (kernel_pml4 == 0 ||
        (virtual_address & (VMM_PAGE_SIZE - 1)) != 0 ||
        (physical_address & (VMM_PAGE_SIZE - 1)) != 0) {
        return false;
    }
    uint64_t *leaf;
    if (!page_table_leaf(virtual_address, true, &leaf)) {
        return false;
    }
    *leaf = (physical_address & PAGE_ADDRESS_MASK) | flags | VMM_PAGE_PRESENT;
    if (kernel_cr3_active) {
        __asm__ volatile ("invlpg (%0)" : : "r"(virtual_address) : "memory");
    }
    return true;
}

bool vmm_map_mmio_uc(uint64_t virtual_address, uint64_t physical_address, size_t length) {
    if (length == 0) {
        return true;
    }
    uint64_t virtual_page = virtual_address & ~(VMM_PAGE_SIZE - 1);
    uint64_t physical_page = physical_address & ~(VMM_PAGE_SIZE - 1);
    uint64_t offset = physical_address - physical_page;
    if (virtual_address - virtual_page != offset ||
        length > UINT64_MAX - offset) {
        return false;
    }
    uint64_t total = (uint64_t)length + offset;
    if (total > UINT64_MAX - (VMM_PAGE_SIZE - 1)) {
        return false;
    }
    uint64_t page_count = (total + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    for (uint64_t i = 0; i < page_count; ++i) {
        if (!vmm_map_page(virtual_page + i * VMM_PAGE_SIZE,
                          physical_page + i * VMM_PAGE_SIZE,
                          VMM_PAGE_WRITABLE | VMM_PAGE_WRITE_THROUGH |
                          VMM_PAGE_CACHE_DISABLE)) {
            return false;
        }
    }
    return true;
}

bool vmm_map_identity_4k(uint64_t physical_address) {
    uint64_t page = physical_address & ~(VMM_PAGE_SIZE - 1);
    return vmm_map_page(page, page, VMM_PAGE_WRITABLE);
}

uint64_t vmm_unmap_page(uint64_t virtual_address) {
    if (kernel_pml4 == 0 || (virtual_address & (VMM_PAGE_SIZE - 1)) != 0) {
        return 0;
    }
    uint64_t *leaf;
    if (!page_table_leaf(virtual_address, false, &leaf) ||
        (*leaf & VMM_PAGE_PRESENT) == 0) {
        return 0;
    }
    uint64_t physical_address = *leaf & PAGE_ADDRESS_MASK;
    *leaf = 0;
    if (kernel_cr3_active) {
        __asm__ volatile ("invlpg (%0)" : : "r"(virtual_address) : "memory");
    }
    return physical_address;
}

bool vmm_unmap_identity_4k(uint64_t physical_address) {
    uint64_t page = physical_address & ~(VMM_PAGE_SIZE - 1);
    return vmm_unmap_page(page) != 0;
}
