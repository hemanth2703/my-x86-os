#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot/boot_info.h"
#include "kernel/pmm.h"

#define PMM_PAGE_SIZE 4096ULL
#define PMM_PAGE_MASK (PMM_PAGE_SIZE - 1ULL)
#define PMM_EFI_CONVENTIONAL_MEMORY 7U
#define PMM_IDENTITY_MAP_LIMIT 0x40000000ULL
#define PMM_PHYSICAL_LIMIT_4G 0x100000000ULL
#define PMM_KERNEL_VMA 0xffffffff80000000ULL
#define PMM_TRAMPOLINE_FRAME 0x8000ULL

typedef struct {
    uint32_t type;
    uint32_t padding;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attributes;
} efi_memory_descriptor_t;

_Static_assert(sizeof(efi_memory_descriptor_t) == 40, "unexpected UEFI memory descriptor size");

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

static uint8_t *usable_bitmap;
static uint8_t *used_bitmap;
static uint64_t frame_count;
static uint64_t free_frames;

static bool add_overflow_u64(uint64_t left, uint64_t right, uint64_t *result) {
    *result = left + right;
    return *result < left;
}

static bool multiply_overflow_u64(uint64_t left, uint64_t right, uint64_t *result) {
    if (left != 0 && right > UINT64_MAX / left) {
        return true;
    }
    *result = left * right;
    return false;
}

static bool bitmap_get(const uint8_t *bitmap, uint64_t index) {
    return (bitmap[index >> 3] & (uint8_t)(1U << (index & 7U))) != 0;
}

static void bitmap_set(uint8_t *bitmap, uint64_t index) {
    bitmap[index >> 3] |= (uint8_t)(1U << (index & 7U));
}

static void bitmap_clear(uint8_t *bitmap, uint64_t index) {
    bitmap[index >> 3] &= (uint8_t)~(uint8_t)(1U << (index & 7U));
}

static uint64_t bitmap_size_bytes(uint64_t pages) {
    return (pages + 7ULL) / 8ULL;
}

static bool ranges_overlap(uint64_t left_start, uint64_t left_size,
                           uint64_t right_start, uint64_t right_size) {
    uint64_t left_end;
    uint64_t right_end;
    if (left_size == 0 || right_size == 0 ||
        add_overflow_u64(left_start, left_size, &left_end) ||
        add_overflow_u64(right_start, right_size, &right_end)) {
        return false;
    }
    return left_start < right_end && right_start < left_end;
}

static bool descriptor_range(const efi_memory_descriptor_t *descriptor,
                             uint64_t *start, uint64_t *end) {
    uint64_t length;
    if (multiply_overflow_u64(descriptor->number_of_pages, PMM_PAGE_SIZE, &length) ||
        add_overflow_u64(descriptor->physical_start, length, end)) {
        return false;
    }
    *start = descriptor->physical_start;
    return true;
}

static bool find_bitmap_region(const boot_info_t *boot_info, uint64_t bytes,
                               uint64_t kernel_start, uint64_t kernel_size,
                               uint64_t *physical_address) {
    const uint8_t *map = (const uint8_t *)(uintptr_t)boot_info->memory_map;
    uint64_t descriptor_count = boot_info->memory_map_size / boot_info->descriptor_size;

    for (uint64_t i = 0; i < descriptor_count; ++i) {
        const efi_memory_descriptor_t *descriptor =
            (const efi_memory_descriptor_t *)(map + i * boot_info->descriptor_size);
        uint64_t start;
        uint64_t end;
        if (descriptor->type != PMM_EFI_CONVENTIONAL_MEMORY ||
            !descriptor_range(descriptor, &start, &end)) {
            continue;
        }

        if (start > UINT64_MAX - PMM_PAGE_MASK) {
            continue;
        }
        uint64_t candidate = (start + PMM_PAGE_MASK) & ~PMM_PAGE_MASK;
        if (end > PMM_IDENTITY_MAP_LIMIT) {
            end = PMM_IDENTITY_MAP_LIMIT;
        }

        while (candidate <= end && bytes <= end - candidate) {
            bool overlaps_reserved = ranges_overlap(candidate, bytes, 0, PMM_PAGE_SIZE) ||
                ranges_overlap(candidate, bytes, PMM_TRAMPOLINE_FRAME, PMM_PAGE_SIZE) ||
                ranges_overlap(candidate, bytes, kernel_start, kernel_size) ||
                ranges_overlap(candidate, bytes, boot_info->memory_map,
                               boot_info->memory_map_size);
            if (!overlaps_reserved) {
                *physical_address = candidate;
                return true;
            }
            if (candidate > UINT64_MAX - PMM_PAGE_SIZE) {
                break;
            }
            candidate += PMM_PAGE_SIZE;
        }
    }
    return false;
}

static void mark_range_reserved(uint64_t start, uint64_t size) {
    uint64_t end;
    if (size == 0 || add_overflow_u64(start, size, &end) ||
        end > UINT64_MAX - PMM_PAGE_MASK) {
        return;
    }
    uint64_t first_page = start / PMM_PAGE_SIZE;
    uint64_t end_page = (end + PMM_PAGE_MASK) / PMM_PAGE_SIZE;
    if (first_page >= frame_count) {
        return;
    }
    if (end_page > frame_count) {
        end_page = frame_count;
    }
    for (uint64_t page = first_page; page < end_page; ++page) {
        bitmap_set(used_bitmap, page);
        bitmap_clear(usable_bitmap, page);
    }
}

bool pmm_init(const boot_info_t *boot_info) {
    if (boot_info == NULL || boot_info->memory_map == 0 ||
        boot_info->memory_map_size == 0 ||
        boot_info->descriptor_size < sizeof(efi_memory_descriptor_t) ||
        boot_info->memory_map_size % boot_info->descriptor_size != 0 ||
        boot_info->memory_map > PMM_IDENTITY_MAP_LIMIT ||
        boot_info->memory_map_size > PMM_IDENTITY_MAP_LIMIT - boot_info->memory_map) {
        return false;
    }

    const uint8_t *map = (const uint8_t *)(uintptr_t)boot_info->memory_map;
    uint64_t descriptor_count = boot_info->memory_map_size / boot_info->descriptor_size;
    uint64_t highest_conventional_address = 0;
    for (uint64_t i = 0; i < descriptor_count; ++i) {
        const efi_memory_descriptor_t *descriptor =
            (const efi_memory_descriptor_t *)(map + i * boot_info->descriptor_size);
        uint64_t start;
        uint64_t end;
        if (descriptor->type == PMM_EFI_CONVENTIONAL_MEMORY) {
            if (!descriptor_range(descriptor, &start, &end)) {
                return false;
            }
            if (end > highest_conventional_address) {
                highest_conventional_address = end;
            }
        }
    }

    frame_count = highest_conventional_address / PMM_PAGE_SIZE;
    if ((highest_conventional_address & PMM_PAGE_MASK) != 0) {
        ++frame_count;
    }
    if (frame_count == 0 || frame_count > UINT64_MAX - 7ULL) {
        return false;
    }

    uint64_t bitmap_bytes = bitmap_size_bytes(frame_count);
    uint64_t metadata_bytes;
    if (multiply_overflow_u64(bitmap_bytes, 2, &metadata_bytes) ||
        metadata_bytes > UINT64_MAX - PMM_PAGE_MASK) {
        return false;
    }
    uint64_t metadata_pages = (metadata_bytes + PMM_PAGE_MASK) / PMM_PAGE_SIZE;
    uint64_t metadata_allocation_size;
    if (multiply_overflow_u64(metadata_pages, PMM_PAGE_SIZE, &metadata_allocation_size)) {
        return false;
    }

    uint64_t kernel_start =
        (uint64_t)(uintptr_t)__kernel_start - PMM_KERNEL_VMA;
    uint64_t kernel_end =
        (uint64_t)(uintptr_t)__kernel_end - PMM_KERNEL_VMA;
    if (kernel_end < kernel_start) {
        return false;
    }

    uint64_t metadata_physical_address;
    if (!find_bitmap_region(boot_info, metadata_allocation_size, kernel_start,
                            kernel_end - kernel_start, &metadata_physical_address)) {
        return false;
    }

    usable_bitmap = (uint8_t *)(uintptr_t)metadata_physical_address;
    used_bitmap = usable_bitmap + bitmap_bytes;
    for (uint64_t i = 0; i < bitmap_bytes; ++i) {
        usable_bitmap[i] = 0;
        used_bitmap[i] = 0xffU;
    }

    for (uint64_t i = 0; i < descriptor_count; ++i) {
        const efi_memory_descriptor_t *descriptor =
            (const efi_memory_descriptor_t *)(map + i * boot_info->descriptor_size);
        uint64_t start;
        uint64_t end;
        if (descriptor->type != PMM_EFI_CONVENTIONAL_MEMORY ||
            !descriptor_range(descriptor, &start, &end)) {
            continue;
        }
        if (start > UINT64_MAX - PMM_PAGE_MASK) {
            continue;
        }
        uint64_t first_page = (start + PMM_PAGE_MASK) / PMM_PAGE_SIZE;
        uint64_t end_page = end / PMM_PAGE_SIZE;
        if (end_page > frame_count) {
            end_page = frame_count;
        }
        for (uint64_t page = first_page; page < end_page; ++page) {
            bitmap_set(usable_bitmap, page);
            bitmap_clear(used_bitmap, page);
        }
    }

    mark_range_reserved(kernel_start, kernel_end - kernel_start);
    mark_range_reserved(boot_info->memory_map, boot_info->memory_map_size);
    mark_range_reserved(metadata_physical_address, metadata_allocation_size);
    mark_range_reserved(0, PMM_PAGE_SIZE);
    mark_range_reserved(PMM_TRAMPOLINE_FRAME, PMM_PAGE_SIZE);

    free_frames = 0;
    for (uint64_t page = 0; page < frame_count; ++page) {
        if (bitmap_get(usable_bitmap, page) && !bitmap_get(used_bitmap, page)) {
            ++free_frames;
        }
    }
    return free_frames != 0;
}

static uint64_t allocate_frame_range(uint64_t limit, uint64_t count) {
    if (usable_bitmap == NULL || count == 0 || count > limit) {
        return 0;
    }

    uint64_t run_start = 0;
    uint64_t run_length = 0;
    for (uint64_t page = 0; page < limit; ++page) {
        if (bitmap_get(usable_bitmap, page) && !bitmap_get(used_bitmap, page)) {
            if (run_length == 0) {
                run_start = page;
            }
            ++run_length;
            if (run_length == count) {
                for (uint64_t allocated = run_start; allocated < run_start + count; ++allocated) {
                    bitmap_set(used_bitmap, allocated);
                }
                free_frames -= count;
                return run_start * PMM_PAGE_SIZE;
            }
        } else {
            run_length = 0;
        }
    }
    return 0;
}

uint64_t pmm_alloc_frame(void) {
    return allocate_frame_range(frame_count, 1);
}

uint64_t pmm_alloc_frame_below_4g(void) {
    uint64_t limit = PMM_PHYSICAL_LIMIT_4G / PMM_PAGE_SIZE;
    if (limit > frame_count) {
        limit = frame_count;
    }
    return allocate_frame_range(limit, 1);
}

uint64_t pmm_alloc_contiguous(uint64_t count) {
    return allocate_frame_range(frame_count, count);
}

bool pmm_free_frame(uint64_t physical_address) {
    if (usable_bitmap == NULL || (physical_address & PMM_PAGE_MASK) != 0) {
        return false;
    }
    uint64_t page = physical_address / PMM_PAGE_SIZE;
    if (page >= frame_count || !bitmap_get(usable_bitmap, page) ||
        !bitmap_get(used_bitmap, page)) {
        return false;
    }
    bitmap_clear(used_bitmap, page);
    ++free_frames;
    return true;
}

uint64_t pmm_free_frame_count(void) {
    return free_frames;
}

bool pmm_is_reserved(uint64_t physical_address) {
    if (usable_bitmap == NULL || (physical_address & PMM_PAGE_MASK) != 0) {
        return true;
    }
    uint64_t page = physical_address / PMM_PAGE_SIZE;
    return page >= frame_count || !bitmap_get(usable_bitmap, page);
}
