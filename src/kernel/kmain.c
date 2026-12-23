#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot/boot_info.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"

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

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
