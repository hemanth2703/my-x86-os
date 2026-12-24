# Makefile — Bare-Metal x86_64 UEFI OS Build & Automated QEMU Test Harness

SHELL := /bin/bash
BUILD_DIR := build
KERNEL_ELF := $(BUILD_DIR)/kernel.elf
BOOT_EFI := $(BUILD_DIR)/BOOTX64.EFI
ESP_IMG := $(BUILD_DIR)/esp.img
NVME_IMG := $(BUILD_DIR)/nvme.img

CC := clang
LD := ld.lld
CC_TARGET_FLAGS := --target=x86_64-unknown-none-elf

UEFI_CC := clang
UEFI_LD ?= lld-link

NVME_ALLOW_WRITES ?= 0
NVME_POLL_MODE ?= 0

CFLAGS := $(CC_TARGET_FLAGS) \
	-std=c11 -O2 -g \
	-ffreestanding -fno-stack-protector -fno-stack-check -fno-lto \
	-fno-PIC -mcmodel=kernel -mno-red-zone \
	-mno-mmx -mno-sse -mno-sse2 \
	-Wall -Wextra -Werror \
	-Iinclude -I. \
	-DNVME_ALLOW_WRITES=$(NVME_ALLOW_WRITES) \
	-DNVME_POLL_MODE=$(NVME_POLL_MODE)

ASFLAGS := $(CC_TARGET_FLAGS) -g -Iinclude -I.
LDFLAGS := -nostdlib -static -z max-page-size=0x1000 -T linker.ld

UEFI_CFLAGS := --target=x86_64-unknown-windows -ffreestanding -fshort-wchar \
	-mno-red-zone -O2 -Wall -Wextra -Werror -Iinclude -I.
UEFI_LDFLAGS := -subsystem:efi_application -entry:efi_main -nodefaultlib

KERNEL_C_SRCS := $(shell find src -path 'src/boot' -prune -o -name '*.c' -print 2>/dev/null | sort)
KERNEL_S_SRCS := $(shell find src -path 'src/boot' -prune -o -name '*.S' -print 2>/dev/null | sort)
BOOT_C_SRCS   := $(shell find src/boot -name '*.c' 2>/dev/null | sort)

KERNEL_OBJS := $(patsubst src/%.c,$(BUILD_DIR)/obj/%.o,$(KERNEL_C_SRCS)) \
	$(patsubst src/%.S,$(BUILD_DIR)/obj/%.o,$(KERNEL_S_SRCS))
BOOT_OBJS   := $(patsubst src/boot/%.c,$(BUILD_DIR)/boot/%.obj,$(BOOT_C_SRCS))

.PHONY: all build disk nvme-disk run test test-smp test-x2apic test-nvme test-full clean info

all: build disk

info:
	@echo "CC=$(CC) LD=$(LD)"
	@echo "KERNEL_C_SRCS=$(KERNEL_C_SRCS)"
	@echo "KERNEL_S_SRCS=$(KERNEL_S_SRCS)"
	@echo "BOOT_C_SRCS=$(BOOT_C_SRCS)"

build: $(KERNEL_ELF) $(BOOT_EFI)

$(BUILD_DIR)/obj/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/obj/kernel/m6.o: CFLAGS += -mgeneral-regs-only
$(BUILD_DIR)/obj/kernel/thread.o: CFLAGS += -mgeneral-regs-only
$(BUILD_DIR)/obj/kernel/keyboard.o: CFLAGS += -mgeneral-regs-only
$(BUILD_DIR)/obj/kernel/string.o: CFLAGS += -fno-builtin

$(BUILD_DIR)/obj/%.o: src/%.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@

$(KERNEL_ELF): $(KERNEL_OBJS) linker.ld
	@if [ -z "$(KERNEL_OBJS)" ]; then \
		echo "[ERROR] No kernel sources found under src/. Start Milestone 1 first."; exit 1; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJS)

$(BUILD_DIR)/boot/%.obj: src/boot/%.c
	@mkdir -p $(dir $@)
	$(UEFI_CC) $(UEFI_CFLAGS) -c $< -o $@

$(BOOT_EFI): $(BOOT_OBJS)
	@if [ -z "$(BOOT_OBJS)" ]; then \
		echo "[WARN] No UEFI bootloader sources found in src/boot/ yet."; \
	else \
		$(UEFI_LD) $(UEFI_LDFLAGS) -out:$@ $(BOOT_OBJS); \
	fi

disk: $(BOOT_EFI) $(KERNEL_ELF)
	@mkdir -p $(BUILD_DIR)
	dd if=/dev/zero of=$(ESP_IMG) bs=1M count=64 status=none
	mkfs.fat -F 32 -n "OSBOOT" $(ESP_IMG) >/dev/null
	mmd -i $(ESP_IMG) ::/EFI ::/EFI/BOOT
	mcopy -i $(ESP_IMG) $(BOOT_EFI) ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $(ESP_IMG) $(KERNEL_ELF) ::/kernel.elf
	@echo "[OK] Built UEFI boot image: $(ESP_IMG)"

nvme-disk: $(NVME_IMG)

$(NVME_IMG):
	./mk_nvme_img.sh $(NVME_IMG)

run: disk nvme-disk
	./test_qemu.sh --mode full --interactive --esp $(ESP_IMG) --nvme $(NVME_IMG)

EXPECT ?= [PASS]
TIMEOUT ?= 8

test: disk
	./test_qemu.sh --mode basic --timeout $(TIMEOUT) --expect "$(EXPECT)" --esp $(ESP_IMG)

test-smp: disk
	./test_qemu.sh --mode smp-xapic --timeout $(TIMEOUT) --expect "$(EXPECT)" --esp $(ESP_IMG)

test-x2apic: disk
	./test_qemu.sh --mode smp-x2apic --timeout $(TIMEOUT) --expect "$(EXPECT)" --esp $(ESP_IMG)

test-nvme: disk nvme-disk
	./test_qemu.sh --mode nvme --timeout $(TIMEOUT) --expect "$(EXPECT)" --esp $(ESP_IMG) --nvme $(NVME_IMG)

test-full: disk nvme-disk
	./test_qemu.sh --mode full --timeout $(TIMEOUT) --expect "$(EXPECT)" --esp $(ESP_IMG) --nvme $(NVME_IMG)

clean:
	rm -rf $(BUILD_DIR)
