#ifndef KERNEL_CONSOLE_H
#define KERNEL_CONSOLE_H

#include <stdbool.h>
#include <stdint.h>
#include "boot/boot_info.h"

#define CONSOLE_COLOR_BLACK   0x00000000U
#define CONSOLE_COLOR_WHITE   0x00FFFFFFU
#define CONSOLE_COLOR_RED     0x00FF0000U
#define CONSOLE_COLOR_GREEN   0x0000FF00U
#define CONSOLE_COLOR_BLUE    0x000000FFU
#define CONSOLE_COLOR_CYAN    0x0000FFFFU
#define CONSOLE_COLOR_YELLOW  0x00FFFF00U

void console_serial_init(void);
bool console_init_gop(const boot_info_t *boot_info);
void console_clear(void);
void console_set_colors(uint32_t foreground, uint32_t background);
void console_putc(char character);
void console_write(const char *text);
void console_set_pixel(uint32_t x, uint32_t y, uint32_t color);
void console_fill_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                       uint32_t color);

#endif
