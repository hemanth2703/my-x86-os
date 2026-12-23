#include <stdint.h>
#include "arch/x86_64/isr.h"

extern void klog(const char *format, ...);

static const char *exception_name(uint64_t vector) {
    static const char *const names[32] = {
        "#DE Divide Error", "#DB Debug", "NMI", "#BP Breakpoint",
        "#OF Overflow", "#BR Bound Range", "#UD Invalid Opcode",
        "#NM Device Not Available", "#DF Double Fault",
        "Coprocessor Segment Overrun", "#TS Invalid TSS",
        "#NP Segment Not Present", "#SS Stack Segment Fault",
        "#GP General Protection", "#PF Page Fault",
        "Reserved", "#MF x87 Floating Point", "#AC Alignment Check",
        "#MC Machine Check", "#XM SIMD Floating Point",
        "#VE Virtualization", "#CP Control Protection",
        "Reserved", "Reserved", "Reserved", "Reserved",
        "Reserved", "Reserved", "#HV Hypervisor",
        "#VC VMM Communication", "#SX Security", "Reserved"
    };
    if (vector < 32) {
        return names[vector];
    }
    return "Reserved Interrupt";
}

static uint64_t read_cr2(void) {
    uint64_t value;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(value));
    return value;
}

static uint64_t read_cr3(void) {
    uint64_t value;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(value));
    return value;
}

static void panic_dump(isr_frame_t *frame) {
    klog("\n[KERNEL PANIC] %s\n", exception_name(frame->vector));
    klog("vector=%u error_code=0x%llx cr2=%p cr3=%p\n",
         (unsigned)frame->vector, (unsigned long long)frame->error_code,
         (void *)(uintptr_t)read_cr2(), (void *)(uintptr_t)read_cr3());
    klog("RAX=%p RBX=%p RCX=%p RDX=%p\n",
         (void *)(uintptr_t)frame->rax, (void *)(uintptr_t)frame->rbx,
         (void *)(uintptr_t)frame->rcx, (void *)(uintptr_t)frame->rdx);
    klog("RSI=%p RDI=%p RBP=%p RSP=%p\n",
         (void *)(uintptr_t)frame->rsi, (void *)(uintptr_t)frame->rdi,
         (void *)(uintptr_t)frame->rbp, (void *)(uintptr_t)frame->rsp);
    klog("R8=%p R9=%p R10=%p R11=%p\n",
         (void *)(uintptr_t)frame->r8, (void *)(uintptr_t)frame->r9,
         (void *)(uintptr_t)frame->r10, (void *)(uintptr_t)frame->r11);
    klog("R12=%p R13=%p R14=%p R15=%p\n",
         (void *)(uintptr_t)frame->r12, (void *)(uintptr_t)frame->r13,
         (void *)(uintptr_t)frame->r14, (void *)(uintptr_t)frame->r15);
    klog("RIP=%p CS=0x%x RFLAGS=%p SS=0x%x\n",
         (void *)(uintptr_t)frame->rip, (unsigned)frame->cs,
         (void *)(uintptr_t)frame->rflags, (unsigned)frame->ss);
}

void isr_dispatch(isr_frame_t *frame) {
    if (frame->vector == 3) {
        klog("[M2] INT3 breakpoint recovered at RIP=%p\n",
             (void *)(uintptr_t)frame->rip);
        return;
    }

    if ((frame->cs & 3U) == 0 && frame->vector != 2 &&
        frame->vector != 8 && frame->vector != 18) {
        uint16_t ss;
        frame->rsp = (uint64_t)(uintptr_t)frame + 160U;
        __asm__ volatile ("mov %%ss, %0" : "=r"(ss));
        frame->ss = ss;
    }

    klog("[M2] UNHANDLED EXCEPTION");
    panic_dump(frame);
    __asm__ volatile ("cli");
    for (;;) {
        __asm__ volatile ("hlt");
    }
}
