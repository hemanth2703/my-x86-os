#ifndef KERNEL_KEYBOARD_H
#define KERNEL_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

bool kbd_init(uint64_t rsdp_address);
bool kbd_controller_present(void);
bool kbd_self_test(void);
char kbd_getc(void);
int kbd_try_getc(void);

#endif
