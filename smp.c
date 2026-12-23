/* smp.c — x86_64 BSP SMP Bring-Up (xAPIC & x2APIC) */
#include "smp.h"
#include <string.h>

#define MSR_IA32_APIC_BASE        0x0000001Bu
#define MSR_IA32_EFER             0xC0000080u
#define MSR_IA32_X2APIC_APICID    0x00000802u
#define MSR_IA32_X2APIC_SVR       0x0000080Fu
#define MSR_IA32_X2APIC_ICR       0x00000830u

#define APIC_BASE_X2APIC_EN       (1ULL << 10)
#define APIC_BASE_GLOBAL_EN       (1ULL << 11)
#define APIC_BASE_ADDR_MASK       0x000FFFFFFFFFF000ULL
#define EFER_LME                  (1u << 8)
#define EFER_NXE                  (1u << 11)

#define XAPIC_REG_ID              0x020u
#define XAPIC_REG_SVR             0x0F0u
#define XAPIC_REG_ICR_LOW         0x300u
#define XAPIC_REG_ICR_HIGH        0x310u

#define ICR_DELIV_INIT            (5u << 8)
#define ICR_DELIV_SIPI            (6u << 8)
#define ICR_DELIV_STATUS_PENDING  (1u << 12)
#define ICR_LEVEL_ASSERT          (1u << 14)
#define ICR_TRIG_LEVEL            (1u << 15)
#define LAPIC_SVR_ENABLE          (1u << 8)
#define LAPIC_SPURIOUS_VEC        0xFFu

extern const uint8_t ap_trampoline_start[];
extern const uint8_t ap_trampoline_end[];

static smp_topology_t    g_topology;
static volatile uint8_t *g_xapic_mmio = NULL;

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)val), "d"((uint32_t)(val >> 32)) : "memory");
}

static inline void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static inline uint32_t xapic_read(uint32_t reg) {
    return *(const volatile uint32_t *)(g_xapic_mmio + reg);
}

static inline void xapic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)(g_xapic_mmio + reg) = val;
    (void)xapic_read(XAPIC_REG_ID);
}

static bool cpu_supports_x2apic(void) {
    uint32_t a, b, c, d;
    cpuid(1, &a, &b, &c, &d);
    return (c & (1u << 21)) != 0;
}

static void lapic_enable_local(apic_mode_t mode) {
    uint64_t apic_base = rdmsr(MSR_IA32_APIC_BASE);
    if (mode == APIC_MODE_X2APIC) {
        if ((apic_base & (APIC_BASE_GLOBAL_EN | APIC_BASE_X2APIC_EN)) !=
            (APIC_BASE_GLOBAL_EN | APIC_BASE_X2APIC_EN)) {
            wrmsr(MSR_IA32_APIC_BASE, apic_base | APIC_BASE_GLOBAL_EN);
            wrmsr(MSR_IA32_APIC_BASE, apic_base | APIC_BASE_GLOBAL_EN | APIC_BASE_X2APIC_EN);
        }
        wrmsr(MSR_IA32_X2APIC_SVR, LAPIC_SVR_ENABLE | LAPIC_SPURIOUS_VEC);
    } else {
        if (!(apic_base & APIC_BASE_GLOBAL_EN)) {
            wrmsr(MSR_IA32_APIC_BASE, apic_base | APIC_BASE_GLOBAL_EN);
        }
        xapic_write(XAPIC_REG_SVR, LAPIC_SVR_ENABLE | LAPIC_SPURIOUS_VEC);
    }
}

static uint32_t lapic_read_id(apic_mode_t mode) {
    return mode == APIC_MODE_X2APIC
        ? (uint32_t)rdmsr(MSR_IA32_X2APIC_APICID)
        : (xapic_read(XAPIC_REG_ID) >> 24);
}

static bool lapic_wait_xapic_idle(void) {
    for (uint32_t i = 0; i < 100000; ++i) {
        if ((xapic_read(XAPIC_REG_ICR_LOW) & ICR_DELIV_STATUS_PENDING) == 0) return true;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

static void lapic_send_ipi(uint32_t dest_apic_id, uint32_t icr_low) {
    if (g_topology.mode == APIC_MODE_X2APIC) {
        __asm__ volatile("mfence; lfence" ::: "memory");
        wrmsr(MSR_IA32_X2APIC_ICR, ((uint64_t)dest_apic_id << 32) | icr_low);
    } else {
        (void)lapic_wait_xapic_idle();
        xapic_write(XAPIC_REG_ICR_HIGH, dest_apic_id << 24);
        xapic_write(XAPIC_REG_ICR_LOW, icr_low);
        (void)lapic_wait_xapic_idle();
    }
}

static void __attribute__((noreturn)) ap_main(uint32_t logical_id, uint32_t apic_id) {
    lapic_enable_local(g_topology.mode);
    cpu_init_per_core(logical_id, apic_id, g_topology.mode);
    ap_mailbox_t *mb = (ap_mailbox_t *)vmm_phys_to_hhdm(SMP_MAILBOX_PHYS);
    __atomic_store_n(&mb->ap_ready, 1u, __ATOMIC_RELEASE);
    for (;;) { __asm__ volatile("sti; hlt"); }
}

static bool poll_ap_ready(volatile uint32_t *flag, uint64_t timeout_us) {
    for (uint64_t e = 0; e < timeout_us; e += 10) {
        if (__atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0) return true;
        timer_delay_us(10);
    }
    return __atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0;
}

static bool wake_single_ap(ap_mailbox_t *mb, uint32_t logical_id, uint32_t target_apic_id, uint32_t efer_flags) {
    void *stack_base = kalloc_stack(SMP_AP_STACK_SIZE);
    if (!stack_base) return false;
    mb->pml4_phys  = vmm_get_kernel_pml4_phys();
    mb->stack_top  = (uint64_t)(uintptr_t)stack_base + SMP_AP_STACK_SIZE;
    mb->entry_fn   = (uint64_t)(uintptr_t)&ap_main;
    mb->cpu_index  = logical_id;
    mb->apic_id    = target_apic_id;
    mb->efer_flags = efer_flags;
    __atomic_store_n(&mb->ap_ready, 0u, __ATOMIC_RELEASE);

    if (g_topology.mode == APIC_MODE_X2APIC) {
        lapic_send_ipi(target_apic_id, ICR_DELIV_INIT | ICR_LEVEL_ASSERT);
    } else {
        lapic_send_ipi(target_apic_id, ICR_DELIV_INIT | ICR_LEVEL_ASSERT | ICR_TRIG_LEVEL);
    }
    timer_delay_us(10000);
    if (g_topology.mode == APIC_MODE_XAPIC) {
        lapic_send_ipi(target_apic_id, ICR_DELIV_INIT | ICR_TRIG_LEVEL);
        timer_delay_us(200);
    }
    const uint32_t sipi_cmd = ICR_DELIV_SIPI | (uint32_t)SMP_TRAMPOLINE_VEC;
    lapic_send_ipi(target_apic_id, sipi_cmd);
    if (poll_ap_ready(&mb->ap_ready, 200)) return true;
    lapic_send_ipi(target_apic_id, sipi_cmd);
    return poll_ap_ready(&mb->ap_ready, 50000);
}

uint32_t smp_bringup_aps(const uint32_t *madt_apic_ids, uint32_t count) {
    memset(&g_topology, 0, sizeof(g_topology));
    uint64_t apic_base = rdmsr(MSR_IA32_APIC_BASE);
    bool need_x2apic = (apic_base & APIC_BASE_X2APIC_EN) != 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (madt_apic_ids[i] >= 0xFFu) { need_x2apic = true; break; }
    }
    if (need_x2apic && cpu_supports_x2apic()) {
        g_topology.mode = APIC_MODE_X2APIC;
    } else {
        g_topology.mode = APIC_MODE_XAPIC;
        g_xapic_mmio = (volatile uint8_t *)vmm_map_mmio_uc(apic_base & APIC_BASE_ADDR_MASK, 4096);
    }
    lapic_enable_local(g_topology.mode);
    g_topology.bsp_apic_id = lapic_read_id(g_topology.mode);
    g_topology.cpus[0] = (cpu_desc_t){ .apic_id = g_topology.bsp_apic_id, .logical_id = 0, .is_bsp = true, .online = true };
    g_topology.total_cpus = 1;
    g_topology.online_cpus = 1;

    size_t tramp_len = (size_t)(ap_trampoline_end - ap_trampoline_start);
    if (tramp_len > SMP_MAILBOX_OFFSET || vmm_get_kernel_pml4_phys() >= 0x100000000ULL) return 1;
    if (!vmm_map_identity_4k(SMP_TRAMPOLINE_PHYS)) return 1;

    uint8_t *tramp_dst = (uint8_t *)vmm_phys_to_hhdm(SMP_TRAMPOLINE_PHYS);
    memset(tramp_dst, 0, 4096);
    memcpy(tramp_dst, ap_trampoline_start, tramp_len);

    uint32_t efer_flags = EFER_LME | ((uint32_t)rdmsr(MSR_IA32_EFER) & EFER_NXE);
    ap_mailbox_t *mb = (ap_mailbox_t *)vmm_phys_to_hhdm(SMP_MAILBOX_PHYS);

    for (uint32_t i = 0; i < count && g_topology.total_cpus < SMP_MAX_CPUS; ++i) {
        uint32_t target_id = madt_apic_ids[i];
        if (target_id == g_topology.bsp_apic_id) continue;
        if (g_topology.mode == APIC_MODE_XAPIC && target_id >= 0xFFu) continue;
        uint32_t logical_id = g_topology.total_cpus++;
        g_topology.cpus[logical_id] = (cpu_desc_t){ .apic_id = target_id, .logical_id = logical_id, .is_bsp = false, .online = false };
        if (wake_single_ap(mb, logical_id, target_id, efer_flags)) {
            g_topology.cpus[logical_id].online = true;
            g_topology.online_cpus++;
            klog("[SMP] CPU %u online (APIC ID %u)\n", logical_id, target_id);
        }
    }
    vmm_unmap_identity_4k(SMP_TRAMPOLINE_PHYS);
    return g_topology.online_cpus;
}

const smp_topology_t *smp_get_topology(void) { return &g_topology; }
