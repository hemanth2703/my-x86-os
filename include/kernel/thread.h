#ifndef KERNEL_THREAD_H
#define KERNEL_THREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*thread_entry_t)(void *argument);

void thread_system_init(void);
bool thread_create(thread_entry_t entry, void *argument);
void thread_yield(void);
void thread_schedule_from_timer(void);
uint32_t thread_finished_count(void);
uint32_t thread_timer_preemptions(void);

#endif
