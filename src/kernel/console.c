#include "kernel/console.h"
#include "kernel/vmm.h"
#include "kernel/heap.h"
#include "kernel/spinlock.h"

typedef struct {
    uint16_t character;
    uint32_t foreground;
    uint32_t background;
} console_cell_t;

static uint32_t *gop_pixels;
static uint32_t gop_width;
static uint32_t gop_height;
static uint32_t gop_stride;
static uint32_t gop_pixel_format;
static bool gop_available;

static console_cell_t *cells;
static uint32_t columns;
static uint32_t rows;
static uint32_t cursor_x;
static uint32_t cursor_y;
static uint32_t foreground = CONSOLE_COLOR_WHITE;
static uint32_t background = CONSOLE_COLOR_BLACK;
static spinlock_t console_lock = SPINLOCK_INITIALIZER;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void console_serial_init(void) {
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x80);
    outb(0x3f8, 0x01);
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x03);
    outb(0x3fa, 0xc7);
    outb(0x3fc, 0x0b);
}

static void serial_putc(char value) {
    uint32_t timeout = 1000000;
    while ((inb(0x3fd) & 0x20U) == 0 && timeout != 0) {
        --timeout;
    }
    outb(0x3f8, (uint8_t)value);
}

void console_set_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (!gop_available || x >= gop_width || y >= gop_height) {
        return;
    }
    uint32_t encoded;
    uint32_t r = (color >> 16) & 0xffU;
    uint32_t g = (color >> 8) & 0xffU;
    uint32_t b = color & 0xffU;
    if (gop_pixel_format == 1U) {
        encoded = (b << 16) | (g << 8) | r;
    } else {
        encoded = (r << 16) | (g << 8) | b;
    }
    gop_pixels[y * gop_stride + x] = encoded;
}

void console_fill_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                       uint32_t color) {
    uint32_t right = x + width;
    uint32_t bottom = y + height;
    if (right < x) {
        right = gop_width;
    }
    if (bottom < y) {
        bottom = gop_height;
    }
    if (x >= gop_width || y >= gop_height) {
        return;
    }
    if (right > gop_width) {
        right = gop_width;
    }
    if (bottom > gop_height) {
        bottom = gop_height;
    }
    for (uint32_t py = y; py < bottom; ++py) {
        for (uint32_t px = x; px < right; ++px) {
            console_set_pixel(px, py, color);
        }
    }
}

static uint8_t font_8x8(char character, uint32_t row) {
    if (character >= 'a' && character <= 'z') {
        character = (char)(character - ('a' - 'A'));
    }
    if (row >= 8U) {
        return 0;
    }

    switch ((unsigned char)character) {
    case 'A': { static const uint8_t p[] = {0x7c,0x82,0x82,0xfe,0x82,0x82,0x82,0x00}; return p[row]; }
    case 'B': { static const uint8_t p[] = {0xfe,0x82,0x82,0xfc,0x82,0x82,0xfe,0x00}; return p[row]; }
    case 'C': { static const uint8_t p[] = {0x7c,0x82,0x80,0x80,0x80,0x82,0x7c,0x00}; return p[row]; }
    case 'D': { static const uint8_t p[] = {0xfc,0x82,0x82,0x82,0x82,0x82,0xfc,0x00}; return p[row]; }
    case 'E': { static const uint8_t p[] = {0xfe,0x80,0x80,0xfc,0x80,0x80,0xfe,0x00}; return p[row]; }
    case 'F': { static const uint8_t p[] = {0xfe,0x80,0x80,0xfc,0x80,0x80,0x80,0x00}; return p[row]; }
    case 'G': { static const uint8_t p[] = {0x7c,0x82,0x80,0x9e,0x82,0x82,0x7c,0x00}; return p[row]; }
    case 'H': { static const uint8_t p[] = {0x82,0x82,0x82,0xfe,0x82,0x82,0x82,0x00}; return p[row]; }
    case 'I': { static const uint8_t p[] = {0x7c,0x10,0x10,0x10,0x10,0x10,0x7c,0x00}; return p[row]; }
    case 'J': { static const uint8_t p[] = {0x1e,0x04,0x04,0x04,0x84,0x84,0x78,0x00}; return p[row]; }
    case 'K': { static const uint8_t p[] = {0x82,0x84,0x88,0xf0,0x88,0x84,0x82,0x00}; return p[row]; }
    case 'L': { static const uint8_t p[] = {0x80,0x80,0x80,0x80,0x80,0x80,0xfe,0x00}; return p[row]; }
    case 'M': { static const uint8_t p[] = {0x82,0xc6,0xaa,0x92,0x82,0x82,0x82,0x00}; return p[row]; }
    case 'N': { static const uint8_t p[] = {0x82,0xc2,0xa2,0x92,0x8a,0x86,0x82,0x00}; return p[row]; }
    case 'O': { static const uint8_t p[] = {0x7c,0x82,0x82,0x82,0x82,0x82,0x7c,0x00}; return p[row]; }
    case 'P': { static const uint8_t p[] = {0xfc,0x82,0x82,0xfc,0x80,0x80,0x80,0x00}; return p[row]; }
    case 'Q': { static const uint8_t p[] = {0x7c,0x82,0x82,0x82,0x8a,0x84,0x7a,0x00}; return p[row]; }
    case 'R': { static const uint8_t p[] = {0xfc,0x82,0x82,0xfc,0x88,0x84,0x82,0x00}; return p[row]; }
    case 'S': { static const uint8_t p[] = {0x7c,0x82,0x80,0x7c,0x02,0x82,0x7c,0x00}; return p[row]; }
    case 'T': { static const uint8_t p[] = {0xfe,0x10,0x10,0x10,0x10,0x10,0x10,0x00}; return p[row]; }
    case 'U': { static const uint8_t p[] = {0x82,0x82,0x82,0x82,0x82,0x82,0x7c,0x00}; return p[row]; }
    case 'V': { static const uint8_t p[] = {0x82,0x82,0x82,0x44,0x44,0x28,0x10,0x00}; return p[row]; }
    case 'W': { static const uint8_t p[] = {0x82,0x82,0x82,0x92,0xaa,0xc6,0x82,0x00}; return p[row]; }
    case 'X': { static const uint8_t p[] = {0x82,0x44,0x28,0x10,0x28,0x44,0x82,0x00}; return p[row]; }
    case 'Y': { static const uint8_t p[] = {0x82,0x44,0x28,0x10,0x10,0x10,0x10,0x00}; return p[row]; }
    case 'Z': { static const uint8_t p[] = {0xfe,0x04,0x08,0x10,0x20,0x40,0xfe,0x00}; return p[row]; }
    case '0': { static const uint8_t p[] = {0x7c,0x82,0x86,0x9a,0xe2,0x82,0x7c,0x00}; return p[row]; }
    case '1': { static const uint8_t p[] = {0x10,0x30,0x10,0x10,0x10,0x10,0x7c,0x00}; return p[row]; }
    case '2': { static const uint8_t p[] = {0x7c,0x82,0x02,0x7c,0x80,0x80,0xfe,0x00}; return p[row]; }
    case '3': { static const uint8_t p[] = {0x7c,0x82,0x02,0x3c,0x02,0x82,0x7c,0x00}; return p[row]; }
    case '4': { static const uint8_t p[] = {0x08,0x18,0x28,0x48,0xfe,0x08,0x08,0x00}; return p[row]; }
    case '5': { static const uint8_t p[] = {0xfe,0x80,0x80,0xfc,0x02,0x82,0x7c,0x00}; return p[row]; }
    case '6': { static const uint8_t p[] = {0x7c,0x82,0x80,0xfc,0x82,0x82,0x7c,0x00}; return p[row]; }
    case '7': { static const uint8_t p[] = {0xfe,0x02,0x04,0x08,0x10,0x20,0x20,0x00}; return p[row]; }
    case '8': { static const uint8_t p[] = {0x7c,0x82,0x82,0x7c,0x82,0x82,0x7c,0x00}; return p[row]; }
    case '9': { static const uint8_t p[] = {0x7c,0x82,0x82,0x7e,0x02,0x82,0x7c,0x00}; return p[row]; }
    case '[': { static const uint8_t p[] = {0x38,0x20,0x20,0x20,0x20,0x20,0x38,0x00}; return p[row]; }
    case ']': { static const uint8_t p[] = {0x38,0x08,0x08,0x08,0x08,0x08,0x38,0x00}; return p[row]; }
    case '-': { static const uint8_t p[] = {0x00,0x00,0x00,0xfe,0x00,0x00,0x00,0x00}; return p[row]; }
    case '.': { static const uint8_t p[] = {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}; return p[row]; }
    case ':': { static const uint8_t p[] = {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}; return p[row]; }
    case '!': { static const uint8_t p[] = {0x10,0x10,0x10,0x10,0x10,0x00,0x10,0x00}; return p[row]; }
    case '_': { static const uint8_t p[] = {0x00,0x00,0x00,0x00,0x00,0x00,0xfe,0x00}; return p[row]; }
    case '/': { static const uint8_t p[] = {0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x00}; return p[row]; }
    default: { static const uint8_t p[] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}; return p[row]; }
    }
}

static void render_cell(uint32_t column, uint32_t line) {
    if (cells == NULL || column >= columns || line >= rows) {
        return;
    }
    console_cell_t *cell = &cells[line * columns + column];
    uint32_t px = column * 8U;
    uint32_t py = line * 8U;
    console_fill_rect(px, py, 8U, 8U, cell->background);
    uint8_t glyph;
    for (uint32_t row = 0; row < 8U; ++row) {
        glyph = font_8x8((char)cell->character, row);
        for (uint32_t bit = 0; bit < 8U; ++bit) {
            if ((glyph & (uint8_t)(0x80U >> bit)) != 0U) {
                console_set_pixel(px + bit, py + row, cell->foreground);
            }
        }
    }
}

static void redraw_all(void) {
    if (!gop_available || cells == NULL) {
        return;
    }
    for (uint32_t line = 0; line < rows; ++line) {
        for (uint32_t column = 0; column < columns; ++column) {
            render_cell(column, line);
        }
    }
}

static void line_feed(void) {
    if (rows == 0) {
        return;
    }
    ++cursor_y;
    if (cursor_y >= rows) {
        if (columns != 0 && cells != NULL) {
            for (uint32_t line = 1; line < rows; ++line) {
                for (uint32_t column = 0; column < columns; ++column) {
                    cells[(line - 1U) * columns + column] =
                        cells[line * columns + column];
                }
            }
            for (uint32_t column = 0; column < columns; ++column) {
                console_cell_t *cell = &cells[(rows - 1U) * columns + column];
                cell->character = ' ';
                cell->foreground = foreground;
                cell->background = background;
            }
        }
        cursor_y = rows - 1U;
        redraw_all();
    }
}

bool console_init_gop(const boot_info_t *boot_info) {
    gop_available = false;
    gop_pixels = NULL;
    if (boot_info == NULL || boot_info->framebuffer_base == 0 ||
        boot_info->framebuffer_width == 0 || boot_info->framebuffer_height == 0) {
        return false;
    }

    gop_width = boot_info->framebuffer_width;
    gop_height = boot_info->framebuffer_height;
    gop_stride = boot_info->pixels_per_scanline;
    gop_pixel_format = boot_info->pixel_format;
    if (gop_stride < gop_width) {
        gop_stride = gop_width;
    }
    size_t length = (size_t)boot_info->framebuffer_size;
    if (length == 0) {
        uint64_t bytes = (uint64_t)gop_stride * gop_height * 4U;
        if (bytes > (uint64_t)(~(size_t)0)) {
            bytes = (uint64_t)(~(size_t)0);
        }
        length = (size_t)bytes;
    }
    length = (length + 4095U) & ~(size_t)4095U;
    uint64_t virtual_address = 0xFFFFFFFF90000000ULL;
    if (!vmm_map_mmio_uc(virtual_address, boot_info->framebuffer_base, length)) {
        return false;
    }
    gop_pixels = (uint32_t *)virtual_address;
    gop_available = true;

    columns = gop_width / 8U;
    rows = gop_height / 8U;
    if (columns == 0 || rows == 0) {
        return true;
    }
    cells = kmalloc((size_t)columns * rows * sizeof(*cells));
    if (cells == NULL) {
        gop_available = false;
        gop_pixels = NULL;
        return false;
    }
    console_clear();
    return true;
}

static void console_clear_unlocked(void) {
    cursor_x = 0;
    cursor_y = 0;
    if (cells != NULL) {
        for (uint32_t line = 0; line < rows; ++line) {
            for (uint32_t column = 0; column < columns; ++column) {
                console_cell_t *cell = &cells[line * columns + column];
                cell->character = ' ';
                cell->foreground = foreground;
                cell->background = background;
            }
        }
    }
    if (gop_available) {
        console_fill_rect(0, 0, gop_width, gop_height, background);
    }
}

void console_clear(void) {
    uint64_t flags = spin_lock_irqsave(&console_lock);
    console_clear_unlocked();
    spin_unlock_irqrestore(&console_lock, flags);
}

void console_set_colors(uint32_t new_foreground, uint32_t new_background) {
    uint64_t flags = spin_lock_irqsave(&console_lock);
    foreground = new_foreground;
    background = new_background;
    spin_unlock_irqrestore(&console_lock, flags);
}

static void console_putc_unlocked(char character) {
    if (character == '\n') {
        serial_putc('\r');
        serial_putc('\n');
        cursor_x = 0;
        line_feed();
        return;
    }
    serial_putc(character);
    if (character == '\r') {
        cursor_x = 0;
        return;
    }
    if (character == '\b') {
        if (cursor_x != 0) {
            --cursor_x;
        }
        return;
    }
    if (character == '\t') {
        uint32_t next = (cursor_x + 8U) & ~7U;
        cursor_x = next < columns ? next : columns;
        return;
    }
    if (cells == NULL || columns == 0 || rows == 0) {
        return;
    }
    if (character < 0x20 || character > 0x7e) {
        character = '?';
    }
    if (cursor_x >= columns) {
        cursor_x = 0;
        line_feed();
    }

    if (cells != NULL) {
        console_cell_t *cell = &cells[cursor_y * columns + cursor_x];
        cell->character = (uint16_t)(unsigned char)character;
        cell->foreground = foreground;
        cell->background = background;
        render_cell(cursor_x, cursor_y);
    }
    ++cursor_x;
    if (cursor_x >= columns) {
        cursor_x = columns;
    }
}

void console_putc(char character) {
    uint64_t flags = spin_lock_irqsave(&console_lock);
    console_putc_unlocked(character);
    spin_unlock_irqrestore(&console_lock, flags);
}

void console_write(const char *text) {
    if (text == NULL) {
        text = "(null)";
    }
    uint64_t flags = spin_lock_irqsave(&console_lock);
    while (*text != '\0') {
        console_putc_unlocked(*text++);
    }
    spin_unlock_irqrestore(&console_lock, flags);
}
