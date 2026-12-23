/* smp.h — Shared ABI for x86_64 INIT-SIPI-SIPI AP Bring-Up */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SMP_TRAMPOLINE_PHYS   0x8000ULL
#define SMP_TRAMPOLINE_VEC    ((uint8_t)(SMP_TRAMPOLINE_PHYS >> 12))
#define SMP_MAILBOX_OFFSET    0x0F00ULL
#define SMP_MAILBOX_PHYS      (SMP_TRAMPOLINE_PHYS + SMP_MAILBOX_OFFSET)
#define SMP_MAX_CPUS          256
#define SMP_AP_STACK_SIZE     (16 * 1024)

typedef struct __attribute__((packed, aligned(8))) {
    uint64_t pml4_phys;
    uint64_t stack_top;
    uint64_t entry_fn;
    uint32_t cpu_index;
    uint32_t apic_id;
    uint32_t ap_ready;
    uint32_t efer_flags;
} ap_mailbox_t;

_Static_assert(sizeof(ap_mailbox_t) == 0x28, "ap_mailbox_t size mismatch");

typedef enum {
    APIC_MODE_XAPIC  = 0,
    APIC_MODE_X2APIC = 1,
} apic_mode_t;

typedef struct {
    uint32_t apic_id;
    uint32_t logical_id;
    bool     is_bsp;
    bool     online;
} cpu_desc_t;

typedef struct {
    apic_mode_t mode;
    uint32_t    total_cpus;
    uint32_t    online_cpus;
    uint32_t    bsp_apic_id;
    cpu_desc_t  cpus[SMP_MAX_CPUS];
} smp_topology_t;

uint32_t smp_bringup_aps(const uint32_t *madt_apic_ids, uint32_t count);
const smp_topology_t *smp_get_topology(void);

extern void    *vmm_phys_to_hhdm(uint64_t phys);
extern void    *vmm_map_mmio_uc(uint64_t phys, size_t size);
extern bool     vmm_map_identity_4k(uint64_t phys);
extern void     vmm_unmap_identity_4k(uint64_t phys);
extern uint64_t vmm_get_kernel_pml4_phys(void);
extern void    *kalloc_stack(size_t bytes);
extern void     timer_delay_us(uint64_t us);
extern void     klog(const char *fmt, ...);
extern void     cpu_init_per_core(uint32_t logical_id, uint32_t apic_id, apic_mode_t mode);
