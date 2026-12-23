#ifndef KERNEL_HEAP_H
#define KERNEL_HEAP_H

#include <stddef.h>

void *kmalloc(size_t size);
void kfree(void *pointer);
void *kalloc_aligned(size_t size, size_t alignment);

#endif
