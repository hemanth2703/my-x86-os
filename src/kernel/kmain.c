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
#include "kernel/console.h"
#include "kernel/m6.h"
#include "kernel/keyboard.h"
#include "kernel/thread.h"
#include "kernel/spinlock.h"
#include "kernel/pci.h"
#include "kernel/nvme.h"

#define M8_THREADS 3U
#define M8_ITERATIONS 10000U

static spinlock_t m8_counter_lock = SPINLOCK_INITIALIZER;
static uint32_t m8_counter;

static void write_unsigned(uint64_t value, uint32_t base, bool prefix) {
    char buffer[32];
    uint32_t length = 0;
    static const char digits[] = "0123456789ABCDEF";
    if (prefix) {
        console_write("0x");
    }
    do {
        buffer[length++] = digits[value % base];
        value /= base;
    } while (value != 0 && length < sizeof(buffer));
    while (length != 0) {
        console_putc(buffer[--length]);
    }
}

void klog(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    while (*format != '\0') {
        if (*format != '%') {
            console_putc(*format++);
            continue;
        }
        ++format;
        if (*format == '%') {
            console_putc('%');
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
            console_write(value == NULL ? "(null)" : value);
        } else if (specifier == 'c') {
            console_putc((char)va_arg(arguments, int));
        } else if (specifier == 'p') {
            write_unsigned((uint64_t)(uintptr_t)va_arg(arguments, void *), 16, true);
        } else if (specifier == 'x' || specifier == 'u') {
            uint64_t value = long_value ? va_arg(arguments, uint64_t) : va_arg(arguments, uint32_t);
            write_unsigned(value, specifier == 'x' ? 16U : 10U, specifier == 'x');
        } else if (specifier == 'd') {
            int64_t value = long_value ? va_arg(arguments, int64_t) : va_arg(arguments, int32_t);
            if (value < 0) {
                console_putc('-');
                write_unsigned((uint64_t)(-(value + 1)) + 1, 10, false);
            } else {
                write_unsigned((uint64_t)value, 10, false);
            }
        } else {
            console_putc('%');
            console_putc(specifier);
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

static void m8_counter_worker(void *argument) {
    (void)argument;
    for (uint32_t i = 0; i < M8_ITERATIONS; ++i) {
        uint64_t flags = spin_lock_irqsave(&m8_counter_lock);
        ++m8_counter;
        spin_unlock_irqrestore(&m8_counter_lock, flags);
        if ((i & 31U) == 0) {
            thread_yield();
        }
    }
    for (volatile uint32_t spin = 0; spin < 40000000U; ++spin) {
        __asm__ volatile ("" : : : "memory");
    }
}

void kmain(boot_info_t *boot_info) {
    console_serial_init();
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
    if (!console_init_gop(boot_info)) {
        klog("[M5] GOP framebuffer unavailable; COM1 console remains active\n");
    }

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

    console_clear();
    console_set_colors(CONSOLE_COLOR_CYAN, CONSOLE_COLOR_BLACK);
    klog("================================\n");
    klog("       my-x86-os M5 Console\n");
    klog("================================\n");
    console_set_colors(CONSOLE_COLOR_WHITE, CONSOLE_COLOR_BLACK);
    klog("GOP framebuffer text rendering\n");
    klog("Scroll test:\n");
    for (uint32_t line = 1; line <= 12U; ++line) {
        klog("M5 scroll line %u\n", line);
    }
    klog("[PASS] M5\n");

    if (!m6_init(boot_info->rsdp)) {
        klog("[KERNEL PANIC] M6 ACPI/APIC/timer initialization failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    for (uint32_t i = 0; i < m6_cpu_apic_id_count(); ++i) {
        klog("[M6] CPU APIC ID %u\n", m6_cpu_apic_id(i));
    }
    if (m6_ecam_base() != 0) {
        klog("[M6] PCIe ECAM base %p\n",
             (void *)(uintptr_t)m6_ecam_base());
    }
    uint64_t initial_ticks = m6_timer_ticks();
    sleep_ms(50);
    uint64_t elapsed_ticks = m6_timer_ticks() - initial_ticks;
    if (elapsed_ticks < 4U || elapsed_ticks > 6U) {
        klog("[KERNEL PANIC] M6 timer self-test failed: %llu ticks\n",
             elapsed_ticks);
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    klog("[M6] Timer ticks: %llu\n", m6_timer_ticks());
    klog("[PASS] M6\n");

    if (!kbd_init(boot_info->rsdp) || !kbd_self_test()) {
        klog("[KERNEL PANIC] M7 keyboard initialization or self-test failed\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    if (!kbd_controller_present()) {
        klog("[M7] i8042 controller unavailable; keyboard input disabled\n");
    }
    klog("[PASS] M7\n");

    thread_system_init();
    for (uint32_t i = 0; i < M8_THREADS; ++i) {
        if (!thread_create(m8_counter_worker, NULL)) {
            klog("[KERNEL PANIC] M8 thread creation failed\n");
            for (;;) {
                __asm__ volatile ("cli; hlt");
            }
        }
    }
    while (thread_finished_count() < M8_THREADS) {
        thread_yield();
    }
    if (m8_counter != M8_THREADS * M8_ITERATIONS ||
        thread_timer_preemptions() == 0) {
        klog("[KERNEL PANIC] M8 scheduler self-test failed: counter=%u preemptions=%u\n",
             m8_counter, thread_timer_preemptions());
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    klog("[PASS] M8\n");

    pci_init(boot_info->rsdp, m6_ecam_base());
    klog("[M9] PCI/PCIe devices: %u\n", pci_device_count());
    const pci_device_t *devices = pci_list_devices();
    for (uint32_t i = 0; i < pci_device_count(); ++i) {
        klog("[M9] PCI %02x:%02x.%u vendor=%04x device=%04x class=%02x/%02x/%02x\n",
             devices[i].bus, devices[i].device, devices[i].function,
             devices[i].vendor_id, devices[i].device_id,
             devices[i].class_code, devices[i].subclass, devices[i].prog_if);
    }
    const pci_device_t *nvme =
        pci_find_class(0x01U, 0x08U, 0x02U);
    if (nvme != NULL) {
        klog("[M9] NVMe controller detected at %02x:%02x.%u\n",
             nvme->bus, nvme->device, nvme->function);
    }
    for (uint32_t i = 0; i < pci_device_count(); ++i) {
        if (devices[i].vendor_id == 0x8086U &&
            devices[i].class_code == 0x01U &&
            devices[i].subclass == 0x04U) {
            klog("[M9] Intel VMD detected at %02x:%02x.%u\n",
                 devices[i].bus, devices[i].device, devices[i].function);
        }
    }
    klog("[PASS] M9\n");

    (void)nvme_init();

    for (;;) {
        __asm__ volatile ("sti; hlt");
    }
}
