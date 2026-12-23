#pragma once

#include <stdint.h>

typedef struct {
    uint64_t memory_map;
    uint64_t memory_map_size;
    uint64_t descriptor_size;
    uint32_t descriptor_version;
    uint32_t reserved;
    uint64_t rsdp;
    uint64_t framebuffer_base;
    uint64_t framebuffer_size;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint32_t pixels_per_scanline;
    uint32_t pixel_format;
} boot_info_t;
