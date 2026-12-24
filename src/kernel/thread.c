#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kernel/heap.h"
#include "kernel/thread.h"

#define THREAD_MAX 16U
#define THREAD_STACK_SIZE (16U * 1024U)

typedef enum {
    THREAD_UNUSED,
    THREAD_RUNNABLE,
    THREAD_FINISHED
} thread_state_t;

typedef struct {
    uintptr_t *stack_pointer;
    void *stack;
    thread_entry_t entry;
    void *argument;
    thread_state_t state;
} thread_t;

static thread_t threads[THREAD_MAX];
static uint32_t thread_count;
static uint32_t current_thread;
static bool scheduler_ready;
static uint32_t timer_preemptions;

extern void thread_context_switch(uintptr_t **old_stack, uintptr_t *new_stack);

static inline uint64_t irq_disable(void) {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags) {
    __asm__ volatile ("pushq %0; popfq" : : "r"(flags) : "memory", "cc");
}

static void schedule(void) {
    if (!scheduler_ready || thread_count == 0) {
        return;
    }

    uint32_t previous = current_thread;
    for (uint32_t offset = 1; offset <= thread_count; ++offset) {
        uint32_t candidate = (previous + offset) % thread_count;
        if (candidate != previous &&
            threads[candidate].state == THREAD_RUNNABLE) {
            current_thread = candidate;
            thread_context_switch(&threads[previous].stack_pointer,
                                 threads[candidate].stack_pointer);
            return;
        }
    }
}

static void thread_bootstrap(void) {
    __asm__ volatile ("sti" : : : "memory");
    thread_t *thread = &threads[current_thread];
    thread->entry(thread->argument);
    uint64_t flags = irq_disable();
    thread->state = THREAD_FINISHED;
    schedule();
    irq_restore(flags);
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

void thread_system_init(void) {
    uint64_t flags = irq_disable();
    uintptr_t main_stack_pointer;
    __asm__ volatile ("mov %%rsp, %0" : "=r"(main_stack_pointer));
    for (uint32_t i = 0; i < THREAD_MAX; ++i) {
        threads[i].stack_pointer = NULL;
        threads[i].stack = NULL;
        threads[i].entry = NULL;
        threads[i].argument = NULL;
        threads[i].state = THREAD_UNUSED;
    }
    thread_count = 1;
    current_thread = 0;
    threads[0].stack_pointer = (uintptr_t *)main_stack_pointer;
    threads[0].state = THREAD_RUNNABLE;
    scheduler_ready = true;
    timer_preemptions = 0;
    irq_restore(flags);
}

bool thread_create(thread_entry_t entry, void *argument) {
    if (entry == NULL) {
        return false;
    }
    uint64_t flags = irq_disable();
    if (!scheduler_ready || thread_count >= THREAD_MAX) {
        irq_restore(flags);
        return false;
    }

    void *stack = kmalloc(THREAD_STACK_SIZE);
    if (stack == NULL) {
        irq_restore(flags);
        return false;
    }
    uintptr_t *stack_top = (uintptr_t *)
        ((((uintptr_t)stack + THREAD_STACK_SIZE) & ~(uintptr_t)0xFU) -
         sizeof(uintptr_t));
    uintptr_t *initial_stack = stack_top - 7;
    initial_stack[0] = 0;
    initial_stack[1] = 0;
    initial_stack[2] = 0;
    initial_stack[3] = 0;
    initial_stack[4] = 0;
    initial_stack[5] = 0;
    initial_stack[6] = (uintptr_t)thread_bootstrap;

    thread_t *thread = &threads[thread_count++];
    thread->stack_pointer = initial_stack;
    thread->stack = stack;
    thread->entry = entry;
    thread->argument = argument;
    thread->state = THREAD_RUNNABLE;
    irq_restore(flags);
    return true;
}

void thread_yield(void) {
    uint64_t flags = irq_disable();
    schedule();
    irq_restore(flags);
}

void thread_schedule_from_timer(void) {
    if (!scheduler_ready) {
        return;
    }
    for (uint32_t i = 0; i < thread_count; ++i) {
        if (i != current_thread && threads[i].state == THREAD_RUNNABLE) {
            ++timer_preemptions;
            break;
        }
    }
    schedule();
}

uint32_t thread_finished_count(void) {
    uint32_t count = 0;
    uint64_t flags = irq_disable();
    for (uint32_t i = 1; i < thread_count; ++i) {
        if (threads[i].state == THREAD_FINISHED) {
            ++count;
        }
    }
    irq_restore(flags);
    return count;
}

uint32_t thread_timer_preemptions(void) {
    uint64_t flags = irq_disable();
    uint32_t count = timer_preemptions;
    irq_restore(flags);
    return count;
}
