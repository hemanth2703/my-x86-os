#ifndef KERNEL_M6_H
#define KERNEL_M6_H

#include <stdbool.h>
#include <stdint.h>

#define M6_MAX_CPUS 256U

bool m6_init(uint64_t rsdp_address);
uint32_t m6_cpu_apic_id_count(void);
uint32_t m6_cpu_apic_id(uint32_t index);
uint64_t m6_ecam_base(void);
uint64_t m6_timer_ticks(void);
void sleep_ms(uint64_t milliseconds);
bool m6_ioapic_set_redirection(uint8_t irq, uint8_t vector,
                               uint8_t destination_apic_id);

#endif
