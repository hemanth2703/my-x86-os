#include <stdint.h>
#include "arch/x86_64/gdt.h"

#define GDT_ENTRIES 5

static uint64_t gdt[GDT_ENTRIES];
static gdt_pointer_t gdt_pointer;
tss_t kernel_tss __attribute__((aligned(16)));

static uint8_t rsp0_stack[16384] __attribute__((aligned(16)));
static uint8_t ist1_stack[16384] __attribute__((aligned(16)));
static uint8_t ist2_stack[16384] __attribute__((aligned(16)));
static uint8_t ist3_stack[16384] __attribute__((aligned(16)));

extern void gdt_load(const gdt_pointer_t *pointer);
extern void tss_load(uint16_t selector);

static void write_tss_descriptor(uint64_t *entries, uint16_t index, tss_t *tss) {
    uint64_t base = (uint64_t)(uintptr_t)tss;
    uint32_t limit = (uint32_t)(sizeof(*tss) - 1U);

    entries[index] =
        (limit & 0xffffULL) |
        ((base & 0xffffffULL) << 16) |
        (0x89ULL << 40) |
        (((uint64_t)(limit >> 16) & 0xfULL) << 48) |
        (((base >> 24) & 0xffULL) << 56);
    entries[index + 1] = base >> 32;
}

void gdt_init(void) {
    for (uint32_t i = 0; i < GDT_ENTRIES; ++i) {
        gdt[i] = 0;
    }

    gdt[1] = 0x00af9a000000ffffULL;
    gdt[2] = 0x00cf92000000ffffULL;

    kernel_tss.reserved0 = 0;
    kernel_tss.rsp0 = (uint64_t)(uintptr_t)rsp0_stack + sizeof(rsp0_stack);
    kernel_tss.rsp1 = 0;
    kernel_tss.rsp2 = 0;
    kernel_tss.reserved1 = 0;
    kernel_tss.ist1 = (uint64_t)(uintptr_t)ist1_stack + sizeof(ist1_stack);
    kernel_tss.ist2 = (uint64_t)(uintptr_t)ist2_stack + sizeof(ist2_stack);
    kernel_tss.ist3 = (uint64_t)(uintptr_t)ist3_stack + sizeof(ist3_stack);
    kernel_tss.ist4 = 0;
    kernel_tss.ist5 = 0;
    kernel_tss.ist6 = 0;
    kernel_tss.ist7 = 0;
    kernel_tss.reserved3 = 0;
    kernel_tss.reserved4 = 0;
    kernel_tss.iomap_base = sizeof(kernel_tss);

    write_tss_descriptor(gdt, 3, &kernel_tss);

    gdt_pointer.limit = (uint16_t)(GDT_ENTRIES * sizeof(uint64_t) - 1U);
    gdt_pointer.base = (uint64_t)(uintptr_t)&gdt[0];

    gdt_load(&gdt_pointer);
    tss_load(GDT_TSS_SELECTOR);
}
