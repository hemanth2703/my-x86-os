#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot/boot_info.h"

#define EFIAPI __attribute__((ms_abi))
#define EFI_ERROR(status) (((int64_t)(status)) < 0)
#define EFI_STATUS_ERROR(code) ((EFI_STATUS)(0x8000000000000000ULL | (code)))
#define EFI_SUCCESS ((EFI_STATUS)0)
#define EFI_BUFFER_TOO_SMALL EFI_STATUS_ERROR(5)
#define EFI_ALLOCATE_MAX_ADDRESS 1U
#define EFI_ALLOCATE_ADDRESS 2U
#define EFI_LOADER_DATA 2U
#define EFI_FILE_MODE_READ 1ULL
#define EFI_PAGE_SIZE 4096ULL
#define PAGE_MASK (EFI_PAGE_SIZE - 1ULL)
#define MAP_BUFFER_SIZE (1024U * 1024U)

typedef uint64_t EFI_STATUS;
typedef uint64_t EFI_UINTN;
typedef void *EFI_HANDLE;
typedef uint16_t EFI_CHAR16;

typedef struct {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
} EFI_GUID;

typedef struct {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
} EFI_TABLE_HEADER;

typedef struct EFI_SYSTEM_TABLE EFI_SYSTEM_TABLE;
typedef struct EFI_BOOT_SERVICES EFI_BOOT_SERVICES;

typedef EFI_STATUS (EFIAPI *EFI_HANDLE_PROTOCOL)(EFI_HANDLE, EFI_GUID *, void **);
typedef EFI_STATUS (EFIAPI *EFI_ALLOCATE_PAGES)(uint32_t, uint32_t, EFI_UINTN, uint64_t *);
typedef EFI_STATUS (EFIAPI *EFI_FREE_PAGES)(uint64_t, EFI_UINTN);
typedef EFI_STATUS (EFIAPI *EFI_GET_MEMORY_MAP)(EFI_UINTN *, void *, uint64_t *, EFI_UINTN *, uint32_t *);
typedef EFI_STATUS (EFIAPI *EFI_ALLOCATE_POOL)(uint32_t, EFI_UINTN, void **);
typedef EFI_STATUS (EFIAPI *EFI_FREE_POOL)(void *);
typedef EFI_STATUS (EFIAPI *EFI_LOCATE_PROTOCOL)(EFI_GUID *, void *, void **);
typedef EFI_STATUS (EFIAPI *EFI_EXIT_BOOT_SERVICES)(EFI_HANDLE, uint64_t);

struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER header;
    void *raise_tpl;
    void *restore_tpl;
    EFI_ALLOCATE_PAGES allocate_pages;
    EFI_FREE_PAGES free_pages;
    EFI_GET_MEMORY_MAP get_memory_map;
    EFI_ALLOCATE_POOL allocate_pool;
    EFI_FREE_POOL free_pool;
    void *create_event;
    void *set_timer;
    void *wait_for_event;
    void *signal_event;
    void *close_event;
    void *check_event;
    void *install_protocol_interface;
    void *reinstall_protocol_interface;
    void *uninstall_protocol_interface;
    EFI_HANDLE_PROTOCOL handle_protocol;
    void *reserved;
    void *register_protocol_notify;
    void *locate_handle;
    void *locate_device_path;
    void *install_configuration_table;
    void *load_image;
    void *start_image;
    void *exit;
    void *unload_image;
    EFI_EXIT_BOOT_SERVICES exit_boot_services;
    void *get_next_monotonic_count;
    void *stall;
    void *set_watchdog_timer;
    void *connect_controller;
    void *disconnect_controller;
    void *open_protocol;
    void *close_protocol;
    void *open_protocol_information;
    void *protocols_per_handle;
    void *locate_handle_buffer;
    EFI_LOCATE_PROTOCOL locate_protocol;
};

struct EFI_SYSTEM_TABLE {
    EFI_TABLE_HEADER header;
    EFI_CHAR16 *firmware_vendor;
    uint32_t firmware_revision;
    EFI_HANDLE console_in_handle;
    void *con_in;
    EFI_HANDLE console_out_handle;
    void *con_out;
    EFI_HANDLE standard_error_handle;
    void *standard_error;
    void *runtime_services;
    EFI_BOOT_SERVICES *boot_services;
    EFI_UINTN number_of_table_entries;
    struct EFI_CONFIGURATION_TABLE *configuration_table;
};

typedef struct EFI_CONFIGURATION_TABLE {
    EFI_GUID vendor_guid;
    void *vendor_table;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    uint32_t revision;
    EFI_HANDLE parent_handle;
    EFI_SYSTEM_TABLE *system_table;
    EFI_HANDLE device_handle;
    void *file_path;
    void *reserved;
    uint32_t load_options_size;
    void *load_options;
    void *image_base;
    uint64_t image_size;
    uint32_t image_code_type;
    uint32_t image_data_type;
    void *unload;
} EFI_LOADED_IMAGE;

typedef struct EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
typedef EFI_STATUS (EFIAPI *EFI_FILE_OPEN)(EFI_FILE_PROTOCOL *, EFI_FILE_PROTOCOL **, EFI_CHAR16 *, uint64_t, uint64_t);
typedef EFI_STATUS (EFIAPI *EFI_FILE_CLOSE)(EFI_FILE_PROTOCOL *);
typedef EFI_STATUS (EFIAPI *EFI_FILE_READ)(EFI_FILE_PROTOCOL *, EFI_UINTN *, void *);
typedef EFI_STATUS (EFIAPI *EFI_FILE_GET_INFO)(EFI_FILE_PROTOCOL *, EFI_GUID *, EFI_UINTN *, void *);

struct EFI_FILE_PROTOCOL {
    uint64_t revision;
    EFI_FILE_OPEN open;
    EFI_FILE_CLOSE close;
    void *delete_file;
    EFI_FILE_READ read;
    void *write;
    void *get_position;
    void *set_position;
    EFI_FILE_GET_INFO get_info;
};

typedef struct {
    uint64_t revision;
    EFI_STATUS (EFIAPI *open_volume)(void *, EFI_FILE_PROTOCOL **);
} EFI_SIMPLE_FILE_SYSTEM;

typedef struct {
    uint32_t version;
    uint32_t horizontal_resolution;
    uint32_t vertical_resolution;
    uint32_t pixel_format;
    uint8_t pixel_information[16];
    uint32_t pixels_per_scanline;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t max_mode;
    uint32_t mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info;
    EFI_UINTN size_of_info;
    uint64_t framebuffer_base;
    EFI_UINTN framebuffer_size;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct {
    void *query_mode;
    void *set_mode;
    void *blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef struct {
    uint64_t size;
    uint64_t file_size;
    uint64_t physical_size;
    uint8_t timestamps_and_attributes[28];
} EFI_FILE_INFO_MIN;

typedef struct {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_header_offset;
    uint64_t section_header_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_header_entry_size;
    uint16_t program_header_count;
    uint16_t section_header_entry_size;
    uint16_t section_header_count;
    uint16_t section_name_index;
} ELF_HEADER;

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;
} ELF_PROGRAM_HEADER;

typedef struct {
    uint32_t type;
    uint32_t pad;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attributes;
} EFI_MEMORY_DESCRIPTOR_MIN;

static EFI_GUID loaded_image_guid = {
    0x5B1B31A1, 0x9562, 0x11d2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID simple_fs_guid = {
    0x964e5b22, 0x6459, 0x11d2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID file_info_guid = {
    0x09576e92, 0x6d3f, 0x11d2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID gop_guid = {
    0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A}
};
static EFI_GUID acpi_20_guid = {
    0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}
};
static EFI_GUID acpi_10_guid = {
    0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}
};

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void serial_init(void) {
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x80);
    outb(0x3f8, 0x01);
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x03);
    outb(0x3fa, 0xc7);
    outb(0x3fc, 0x0b);
}

static void serial_write(const char *text) {
    while (*text != '\0') {
        if (*text == '\n') {
            outb(0x3f8, '\r');
        }
        outb(0x3f8, (uint8_t)*text++);
    }
}

static void serial_hex(uint64_t value) {
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 60; shift >= 0; shift -= 4) {
        outb(0x3f8, (uint8_t)digits[(value >> (uint32_t)shift) & 0x0f]);
    }
}

__attribute__((noreturn))
static void fail(const char *message, EFI_STATUS status) {
    serial_write("[BOOT ERROR] ");
    serial_write(message);
    serial_write(" status=0x");
    serial_hex(status);
    serial_write("\n");
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static void *allocate_pool(EFI_BOOT_SERVICES *bs, EFI_UINTN size) {
    void *buffer = NULL;
    EFI_STATUS status = bs->allocate_pool(EFI_LOADER_DATA, size, &buffer);
    if (EFI_ERROR(status)) {
        fail("AllocatePool", status);
    }
    return buffer;
}

static void zero_bytes(void *destination, EFI_UINTN size) {
    uint8_t *bytes = destination;
    for (EFI_UINTN i = 0; i < size; ++i) {
        bytes[i] = 0;
    }
}

static void copy_bytes(void *destination, const void *source, EFI_UINTN size) {
    uint8_t *out = destination;
    const uint8_t *in = source;
    for (EFI_UINTN i = 0; i < size; ++i) {
        out[i] = in[i];
    }
}

static bool guid_equal(const EFI_GUID *left, const EFI_GUID *right) {
    const uint8_t *a = (const uint8_t *)left;
    const uint8_t *b = (const uint8_t *)right;
    for (EFI_UINTN i = 0; i < sizeof(EFI_GUID); ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static uint64_t find_rsdp(EFI_SYSTEM_TABLE *system_table) {
    uint64_t fallback = 0;
    for (EFI_UINTN i = 0; i < system_table->number_of_table_entries; ++i) {
        EFI_CONFIGURATION_TABLE *entry = &system_table->configuration_table[i];
        if (guid_equal(&entry->vendor_guid, &acpi_20_guid)) {
            return (uint64_t)(uintptr_t)entry->vendor_table;
        }
        if (guid_equal(&entry->vendor_guid, &acpi_10_guid)) {
            fallback = (uint64_t)(uintptr_t)entry->vendor_table;
        }
    }
    return fallback;
}

static uint64_t read_kernel(EFI_BOOT_SERVICES *bs, EFI_HANDLE image, EFI_SYSTEM_TABLE *system_table,
                            ELF_HEADER **elf_out) {
    EFI_LOADED_IMAGE *loaded = NULL;
    EFI_STATUS status = bs->handle_protocol(image, &loaded_image_guid, (void **)&loaded);
    if (EFI_ERROR(status) || loaded == NULL) {
        fail("LoadedImage protocol", status);
    }

    EFI_SIMPLE_FILE_SYSTEM *filesystem = NULL;
    status = bs->handle_protocol(loaded->device_handle, &simple_fs_guid, (void **)&filesystem);
    if (EFI_ERROR(status) || filesystem == NULL) {
        fail("SimpleFileSystem protocol", status);
    }

    EFI_FILE_PROTOCOL *root = NULL;
    status = filesystem->open_volume(filesystem, &root);
    if (EFI_ERROR(status)) {
        fail("OpenVolume", status);
    }

    EFI_FILE_PROTOCOL *file = NULL;
    static EFI_CHAR16 kernel_name[] = {'k', 'e', 'r', 'n', 'e', 'l', '.', 'e', 'l', 'f', 0};
    status = root->open(root, &file, kernel_name, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        fail("Open kernel.elf", status);
    }

    uint8_t info_buffer[256];
    EFI_UINTN info_size = sizeof(info_buffer);
    status = file->get_info(file, &file_info_guid, &info_size, info_buffer);
    if (EFI_ERROR(status)) {
        fail("GetInfo kernel.elf", status);
    }
    uint64_t file_size = ((EFI_FILE_INFO_MIN *)info_buffer)->file_size;
    if (file_size < sizeof(ELF_HEADER) || file_size > 64ULL * 1024ULL * 1024ULL) {
        fail("Invalid kernel.elf size", EFI_STATUS_ERROR(2));
    }

    uint8_t *file_data = allocate_pool(bs, file_size);
    EFI_UINTN bytes_read = file_size;
    status = file->read(file, &bytes_read, file_data);
    if (EFI_ERROR(status) || bytes_read != file_size) {
        fail("Read kernel.elf", status);
    }
    (void)root->close(root);
    (void)file->close(file);

    ELF_HEADER *elf = (ELF_HEADER *)file_data;
    if (elf->ident[0] != 0x7f || elf->ident[1] != 'E' || elf->ident[2] != 'L' ||
        elf->ident[3] != 'F' || elf->ident[4] != 2 || elf->machine != 62 ||
        elf->program_header_entry_size != sizeof(ELF_PROGRAM_HEADER) ||
        elf->program_header_offset > file_size ||
        (uint64_t)elf->program_header_count * elf->program_header_entry_size >
            file_size - elf->program_header_offset) {
        fail("Invalid kernel ELF64 image", EFI_STATUS_ERROR(2));
    }

    ELF_PROGRAM_HEADER *programs = (ELF_PROGRAM_HEADER *)(file_data + elf->program_header_offset);
    bool loaded_segment = false;
    for (uint16_t i = 0; i < elf->program_header_count; ++i) {
        ELF_PROGRAM_HEADER *program = &programs[i];
        if (program->type != 1) {
            continue;
        }
        if (program->file_size > program->memory_size || program->offset > file_size ||
            program->file_size > file_size - program->offset ||
            (program->physical_address & PAGE_MASK) != 0 ||
            program->memory_size > UINT64_MAX - PAGE_MASK) {
            fail("Invalid kernel ELF segment", EFI_STATUS_ERROR(2));
        }
        uint64_t pages = (program->memory_size + PAGE_MASK) / EFI_PAGE_SIZE;
        uint64_t physical = program->physical_address;
        status = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA, pages, &physical);
        if (EFI_ERROR(status)) {
            fail("Allocate kernel segment", status);
        }
        copy_bytes((void *)(uintptr_t)physical, file_data + program->offset, program->file_size);
        zero_bytes((void *)(uintptr_t)(physical + program->file_size),
                   program->memory_size - program->file_size);
        loaded_segment = true;
    }
    if (!loaded_segment || elf->entry < 0xffffffff80000000ULL ||
        elf->entry >= 0xffffffffc0000000ULL) {
        fail("Kernel ELF has no valid loadable entry", EFI_STATUS_ERROR(2));
    }

    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    status = bs->locate_protocol(&gop_guid, NULL, (void **)&gop);
    if (EFI_ERROR(status) || gop == NULL || gop->mode == NULL || gop->mode->info == NULL) {
        fail("GraphicsOutput protocol", status);
    }

    boot_info_t *boot_info = allocate_pool(bs, sizeof(*boot_info));
    zero_bytes(boot_info, sizeof(*boot_info));
    boot_info->rsdp = find_rsdp(system_table);
    boot_info->framebuffer_base = gop->mode->framebuffer_base;
    boot_info->framebuffer_size = gop->mode->framebuffer_size;
    boot_info->framebuffer_width = gop->mode->info->horizontal_resolution;
    boot_info->framebuffer_height = gop->mode->info->vertical_resolution;
    boot_info->pixels_per_scanline = gop->mode->info->pixels_per_scanline;
    boot_info->pixel_format = gop->mode->info->pixel_format;
    *elf_out = elf;
    return (uint64_t)(uintptr_t)boot_info;
}

static void setup_page_tables(EFI_BOOT_SERVICES *bs, uint64_t *pml4_out) {
    uint64_t allocation = 0xffffffffULL;
    EFI_STATUS status = bs->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, 3, &allocation);
    if (EFI_ERROR(status)) {
        fail("Allocate page tables", status);
    }
    uint64_t *pml4 = (uint64_t *)(uintptr_t)allocation;
    uint64_t *pdpt = pml4 + 512;
    uint64_t *pd = pdpt + 512;
    zero_bytes(pml4, 3 * EFI_PAGE_SIZE);

    pml4[0] = allocation + EFI_PAGE_SIZE | 3ULL;
    pml4[511] = allocation + EFI_PAGE_SIZE | 3ULL;
    pdpt[0] = allocation + 2 * EFI_PAGE_SIZE | 3ULL;
    pdpt[510] = allocation + 2 * EFI_PAGE_SIZE | 3ULL;
    for (uint64_t i = 0; i < 512; ++i) {
        pd[i] = (i * 0x200000ULL) | 0x83ULL;
    }
    *pml4_out = allocation;
}

__attribute__((noreturn))
static void enter_kernel(uint64_t entry, uint64_t stack_top, uint64_t boot_info, uint64_t pml4) {
    register uint64_t root __asm__("rax") = pml4;
    register uint64_t stack __asm__("rsi") = stack_top;
    register uint64_t argument __asm__("rdi") = boot_info;
    register uint64_t target __asm__("rdx") = entry;
    __asm__ volatile (
        "movq %%rax, %%cr3\n\t"
        "movq %%rsi, %%rsp\n\t"
        "andq $-16, %%rsp\n\t"
        "subq $8, %%rsp\n\t"
        "jmp *%%rdx\n\t"
        : "+a"(root), "+S"(stack), "+D"(argument), "+d"(target)
        :
        : "memory");
    __builtin_unreachable();
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *system_table) {
    serial_init();
    serial_write("[M1] UEFI bootloader started\n");

    EFI_BOOT_SERVICES *bs = system_table->boot_services;
    ELF_HEADER *elf = NULL;
    uint64_t boot_info_address = read_kernel(bs, image, system_table, &elf);

    uint64_t pml4 = 0;
    setup_page_tables(bs, &pml4);

    uint64_t stack_address = 0xffffffffULL;
    EFI_STATUS status = bs->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, 16, &stack_address);
    if (EFI_ERROR(status)) {
        fail("Allocate kernel stack", status);
    }
    uint64_t stack_top = stack_address + 16 * EFI_PAGE_SIZE;

    uint8_t *map_buffer = allocate_pool(bs, MAP_BUFFER_SIZE);
    EFI_UINTN map_size = MAP_BUFFER_SIZE;
    uint64_t map_key = 0;
    EFI_UINTN descriptor_size = 0;
    uint32_t descriptor_version = 0;
    status = bs->get_memory_map(&map_size, map_buffer, &map_key, &descriptor_size, &descriptor_version);
    if (EFI_ERROR(status)) {
        fail("GetMemoryMap", status);
    }

    boot_info_t *boot_info = (boot_info_t *)(uintptr_t)boot_info_address;
    boot_info->memory_map = (uint64_t)(uintptr_t)map_buffer;
    boot_info->memory_map_size = map_size;
    boot_info->descriptor_size = descriptor_size;
    boot_info->descriptor_version = descriptor_version;

    status = bs->exit_boot_services(image, map_key);
    if (EFI_ERROR(status)) {
        map_size = MAP_BUFFER_SIZE;
        status = bs->get_memory_map(&map_size, map_buffer, &map_key, &descriptor_size, &descriptor_version);
        if (EFI_ERROR(status)) {
            fail("Refresh memory map", status);
        }
        boot_info->memory_map_size = map_size;
        boot_info->descriptor_size = descriptor_size;
        boot_info->descriptor_version = descriptor_version;
        status = bs->exit_boot_services(image, map_key);
        if (EFI_ERROR(status)) {
            fail("ExitBootServices", status);
        }
    }

    serial_write("[M1] ExitBootServices complete; transferring to higher-half kernel\n");
    enter_kernel(elf->entry, stack_top, boot_info_address, pml4);
}
