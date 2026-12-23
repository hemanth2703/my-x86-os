#ifndef KERNEL_SPINLOCK_H
#define KERNEL_SPINLOCK_H

#include <stdint.h>

typedef struct {
    volatile uint32_t value;
} spinlock_t;

#define SPINLOCK_INITIALIZER { 0 }

static inline uint64_t spin_lock_irqsave(spinlock_t *lock) {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    uint32_t value = 1;
    for (;;) {
        __asm__ volatile ("xchgl %0, %1"
                          : "+r"(value), "+m"(lock->value)
                          :
                          : "memory");
        if (value == 0) {
            break;
        }
        do {
            __asm__ volatile ("pause" : : : "memory");
        } while (lock->value != 0);
        value = 1;
    }
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *lock, uint64_t flags) {
    __asm__ volatile ("movl $0, %0" : "=m"(lock->value) : : "memory");
    __asm__ volatile ("pushq %0; popfq" : : "r"(flags) : "memory", "cc");
}

#endif
