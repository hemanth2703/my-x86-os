#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot/boot_info.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"
#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void serial_init(void) {
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x80);
    outb(0x3f8, 0x01);
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x03);
    outb(0x3fa, 0xc7);
    outb(0x3fc, 0x0b);
}

static void serial_putc(char value) {
    uint32_t timeout = 1000000;
    while ((inb(0x3fd) & 0x20U) == 0 && timeout != 0) {
        --timeout;
    }
    outb(0x3f8, (uint8_t)value);
}

static void serial_write(const char *text) {
    while (*text != '\0') {
        if (*text == '\n') {
            serial_putc('\r');
        }
        serial_putc(*text++);
    }
}

static void write_unsigned(uint64_t value, uint32_t base, bool prefix) {
    char buffer[32];
    uint32_t length = 0;
    static const char digits[] = "0123456789ABCDEF";
    if (prefix) {
        serial_write("0x");
    }
    do {
        buffer[length++] = digits[value % base];
        value /= base;
    } while (value != 0 && length < sizeof(buffer));
    while (length != 0) {
        serial_putc(buffer[--length]);
    }
}

void klog(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    while (*format != '\0') {
        if (*format != '%') {
            if (*format == '\n') {
                serial_putc('\r');
            }
            serial_putc(*format++);
            continue;
        }
        ++format;
        if (*format == '%') {
            serial_putc('%');
            ++format;
            continue;
        }
        bool long_value = false;
        if (*format == 'l') {
            long_value = true;
            ++format;
            if (*format == 'l') {
                ++format;
            }
        }
        char specifier = *format++;
        if (specifier == 's') {
            const char *value = va_arg(arguments, const char *);
            serial_write(value == NULL ? "(null)" : value);
        } else if (specifier == 'c') {
            serial_putc((char)va_arg(arguments, int));
        } else if (specifier == 'p') {
            write_unsigned((uint64_t)(uintptr_t)va_arg(arguments, void *), 16, true);
        } else if (specifier == 'x' || specifier == 'u') {
            uint64_t value = long_value ? va_arg(arguments, uint64_t) : va_arg(arguments, uint32_t);
            write_unsigned(value, specifier == 'x' ? 16U : 10U, specifier == 'x');
        } else if (specifier == 'd') {
            int64_t value = long_value ? va_arg(arguments, int64_t) : va_arg(arguments, int32_t);
            if (value < 0) {
                serial_putc('-');
                write_unsigned((uint64_t)(-(value + 1)) + 1, 10, false);
            } else {
                write_unsigned((uint64_t)value, 10, false);
            }
        } else {
            serial_putc('%');
            serial_putc(specifier);
        }
    }
    va_end(arguments);
}

static uint32_t memory_map_count(const boot_info_t *boot_info) {
    if (boot_info->descriptor_size == 0) {
        return 0;
    }
    return (uint32_t)(boot_info->memory_map_size / boot_info->descriptor_size);
}

void kmain(boot_info_t *boot_info) {
    serial_init();
    klog("[M1] Higher-half kernel entry reached\n");
    if (boot_info == NULL) {
        klog("[KERNEL PANIC] Missing boot information\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    klog("[M1] UEFI memory map: %u descriptors at %p\n",
         memory_map_count(boot_info), (void *)(uintptr_t)boot_info->memory_map);
    klog("[M1] ACPI RSDP: %p\n", (void *)(uintptr_t)boot_info->rsdp);
    klog("[M1] GOP framebuffer: %ux%u at %p (%u bytes)\n",
         boot_info->framebuffer_width, boot_info->framebuffer_height,
         (void *)(uintptr_t)boot_info->framebuffer_base,
         (uint32_t)boot_info->framebuffer_size);
    klog("[PASS] M1\n");

    gdt_init();
    klog("[M2] 64-bit GDT and TSS with IST stacks initialized\n");
    idt_init();
    klog("[M2] 256-entry IDT initialized\n");
    klog("[M2] Controlled breakpoint test\n");
    __asm__ volatile ("int $3");
    klog("[PASS] M2\n");

    if (!pmm_init(boot_info)) {
        klog("[KERNEL PANIC] Physical memory manager initialization failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    klog("[M3] PMM initialized: %llu free frames\n", pmm_free_frame_count());

    if (!pmm_is_reserved(0x8000ULL)) {
        klog("[KERNEL PANIC] AP trampoline frame 0x8000 is not reserved\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    klog("[M3] AP trampoline frame 0x8000 reserved\n");

    uint64_t below_4g_frame = pmm_alloc_frame_below_4g();
    uint64_t contiguous_frames = pmm_alloc_contiguous(2);
    if (below_4g_frame == 0 || below_4g_frame >= 0x100000000ULL ||
        contiguous_frames == 0) {
        if (below_4g_frame != 0) {
            (void)pmm_free_frame(below_4g_frame);
        }
        if (contiguous_frames != 0) {
            (void)pmm_free_frame(contiguous_frames);
            (void)pmm_free_frame(contiguous_frames + 4096ULL);
        }
        klog("[KERNEL PANIC] PMM allocation API self-test failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    bool below_4g_freed = pmm_free_frame(below_4g_frame);
    bool contiguous_first_freed = pmm_free_frame(contiguous_frames);
    bool contiguous_second_freed = pmm_free_frame(contiguous_frames + 4096ULL);
    if (!below_4g_freed || !contiguous_first_freed || !contiguous_second_freed) {
        klog("[KERNEL PANIC] PMM allocation API self-test free failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    uint64_t initial_free_frames = pmm_free_frame_count();
    uint64_t allocated_frames[1024];
    uint32_t allocated_count = 0;
    while (allocated_count < 1024) {
        uint64_t frame = pmm_alloc_frame();
        if (frame == 0) {
            break;
        }
        allocated_frames[allocated_count++] = frame;
    }
    if (allocated_count != 1024) {
        while (allocated_count != 0) {
            (void)pmm_free_frame(allocated_frames[--allocated_count]);
        }
        klog("[KERNEL PANIC] PMM self-test could not allocate 1024 frames\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    while (allocated_count != 0) {
        if (!pmm_free_frame(allocated_frames[--allocated_count])) {
            klog("[KERNEL PANIC] PMM self-test frame free failed\n");
            for (;;) {
                __asm__ volatile ("cli; hlt");
            }
        }
    }
    if (pmm_free_frame_count() != initial_free_frames) {
        klog("[KERNEL PANIC] PMM self-test leaked frames\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    klog("[M3] Allocated and freed 1024 frames with zero leaks\n");
    klog("[PASS] M3\n");

    if (!vmm_init()) {
        klog("[KERNEL PANIC] Virtual memory manager initialization failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    vmm_switch_to_kernel_cr3();

    uint8_t *heap_test = kalloc_aligned(128, 64);
    if (heap_test == NULL || ((uintptr_t)heap_test & 63U) != 0) {
        klog("[KERNEL PANIC] Heap aligned allocation failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    for (size_t i = 0; i < 128; ++i) {
        heap_test[i] = (uint8_t)(i ^ 0x5aU);
    }
    bool heap_test_ok = true;
    for (size_t i = 0; i < 128; ++i) {
        if (heap_test[i] != (uint8_t)(i ^ 0x5aU)) {
            heap_test_ok = false;
            break;
        }
    }
    kfree(heap_test);
    void *heap_test_again = kmalloc(32);
    if (!heap_test_ok || heap_test_again == NULL) {
        klog("[KERNEL PANIC] Heap read/write/free self-test failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    kfree(heap_test_again);
    klog("[PASS] M4\n");

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
