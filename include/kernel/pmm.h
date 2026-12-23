#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "boot/boot_info.h"

bool pmm_init(const boot_info_t *boot_info);
uint64_t pmm_alloc_frame(void);
uint64_t pmm_alloc_frame_below_4g(void);
uint64_t pmm_alloc_contiguous(uint64_t frame_count);
bool pmm_free_frame(uint64_t physical_address);
uint64_t pmm_free_frame_count(void);
bool pmm_is_reserved(uint64_t physical_address);
