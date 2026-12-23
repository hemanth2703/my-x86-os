#include <stdint.h>
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"

extern void *const isr_stub_table[256];

#define IDT_ENTRIES 256

static idt_entry_t idt[IDT_ENTRIES] __attribute__((aligned(16)));
static idt_pointer_t idt_pointer;

static void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t ist) {
    idt[vector].offset_low = (uint16_t)handler;
    idt[vector].selector = GDT_KERNEL_CODE_SELECTOR;
    idt[vector].ist = ist & 0x7U;
    idt[vector].type_attributes = 0x8e;
    idt[vector].offset_mid = (uint16_t)(handler >> 16);
    idt[vector].offset_high = (uint32_t)(handler >> 32);
    idt[vector].reserved = 0;
}

extern void idt_load(const idt_pointer_t *pointer);

void idt_init(void) {
    for (uint32_t i = 0; i < IDT_ENTRIES; ++i) {
        idt_set_gate((uint8_t)i, (uint64_t)(uintptr_t)isr_stub_table[i], 0);
    }

    idt_set_gate(2, (uint64_t)(uintptr_t)isr_stub_table[2], 2);
    idt_set_gate(8, (uint64_t)(uintptr_t)isr_stub_table[8], 1);
    idt_set_gate(18, (uint64_t)(uintptr_t)isr_stub_table[18], 3);

    idt_pointer.limit = (uint16_t)(sizeof(idt) - 1U);
    idt_pointer.base = (uint64_t)(uintptr_t)&idt[0];
    idt_load(&idt_pointer);
}
