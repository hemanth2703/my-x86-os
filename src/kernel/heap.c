#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/spinlock.h"

#define KHEAP_BASE 0xffffc00000000000ULL
#define HEAP_ALIGNMENT 16U

typedef struct heap_block {
    struct heap_block *next;
    size_t size;
} heap_block_t;

static heap_block_t *free_blocks;
static uint64_t heap_mapped_bytes;
static spinlock_t heap_lock = SPINLOCK_INITIALIZER;

static uintptr_t align_up(uintptr_t value, size_t alignment) {
    return (value + alignment - 1) & ~((uintptr_t)alignment - 1);
}

static bool heap_extend(size_t minimum_size) {
    size_t pages = (minimum_size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    if (pages == 0) {
        pages = 1;
    }
    if (pages > (UINT64_MAX - heap_mapped_bytes) / VMM_PAGE_SIZE) {
        return false;
    }
    uint64_t mapped_start = heap_mapped_bytes;
    size_t mapped_count = 0;
    for (; mapped_count < pages; ++mapped_count) {
        uint64_t physical = pmm_alloc_frame();
        if (physical == 0 ||
            !vmm_map_page(KHEAP_BASE + mapped_start + mapped_count * VMM_PAGE_SIZE,
                          physical, VMM_PAGE_WRITABLE)) {
            if (physical != 0) {
                (void)pmm_free_frame(physical);
            }
            while (mapped_count != 0) {
                --mapped_count;
                uint64_t virtual_address =
                    KHEAP_BASE + mapped_start + mapped_count * VMM_PAGE_SIZE;
                uint64_t mapped_physical = vmm_unmap_page(virtual_address);
                if (mapped_physical != 0) {
                    (void)pmm_free_frame(mapped_physical);
                }
            }
            return false;
        }
    }
    heap_mapped_bytes += pages * VMM_PAGE_SIZE;

    heap_block_t *block = (heap_block_t *)(uintptr_t)(KHEAP_BASE + mapped_start);
    block->size = (size_t)(pages * VMM_PAGE_SIZE);
    block->next = NULL;
    heap_block_t **link = &free_blocks;
    while (*link != NULL && (uintptr_t)*link < (uintptr_t)block) {
        link = &(*link)->next;
    }
    block->next = *link;
    *link = block;
    if (block->next != NULL &&
        (uintptr_t)block + block->size == (uintptr_t)block->next) {
        block->size += block->next->size;
        block->next = block->next->next;
    }
    heap_block_t *previous = NULL;
    for (heap_block_t *current = free_blocks;
         current != NULL && current != block; current = current->next) {
        previous = current;
    }
    if (previous != NULL &&
        (uintptr_t)previous + previous->size == (uintptr_t)block) {
        previous->size += block->size;
        previous->next = block->next;
    }
    return true;
}

void *kalloc_aligned(size_t size, size_t alignment) {
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    if (size == 0) {
        size = 1;
    }
    if (alignment < HEAP_ALIGNMENT) {
        alignment = HEAP_ALIGNMENT;
    }
    if ((alignment & (alignment - 1)) != 0 ||
        size > SIZE_MAX - sizeof(heap_block_t) - sizeof(heap_block_t *) - alignment) {
        spin_unlock_irqrestore(&heap_lock, flags);
        return NULL;
    }
    size_t required = size + sizeof(heap_block_t) + sizeof(heap_block_t *) + alignment - 1;

    for (;;) {
        heap_block_t **link = &free_blocks;
        while (*link != NULL) {
            heap_block_t *block = *link;
            if (block->size >= required) {
                *link = block->next;
                uintptr_t result = align_up((uintptr_t)block + sizeof(*block) +
                                            sizeof(heap_block_t *), alignment);
                ((heap_block_t **)result)[-1] = block;
                spin_unlock_irqrestore(&heap_lock, flags);
                return (void *)result;
            }
            link = &block->next;
        }
        if (!heap_extend(required)) {
            spin_unlock_irqrestore(&heap_lock, flags);
            return NULL;
        }
    }
}

void *kmalloc(size_t size) {
    return kalloc_aligned(size, HEAP_ALIGNMENT);
}

void kfree(void *pointer) {
    if (pointer == NULL) {
        return;
    }
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    heap_block_t *block = ((heap_block_t **)pointer)[-1];
    heap_block_t **link = &free_blocks;
    while (*link != NULL && (uintptr_t)*link < (uintptr_t)block) {
        link = &(*link)->next;
    }
    block->next = *link;
    *link = block;

    if (block->next != NULL &&
        (uintptr_t)block + block->size == (uintptr_t)block->next) {
        block->size += block->next->size;
        block->next = block->next->next;
    }
    heap_block_t *previous = NULL;
    for (heap_block_t *current = free_blocks;
         current != NULL && current != block; current = current->next) {
        previous = current;
    }
    if (previous != NULL &&
        (uintptr_t)previous + previous->size == (uintptr_t)block) {
        previous->size += block->size;
        previous->next = block->next;
    }
    spin_unlock_irqrestore(&heap_lock, flags);
}
