# AGENTS.md — Bare-Metal x86_64 OS Engineering Rules

You are working on a **12-milestone bare-metal x86_64 UEFI operating system** (`ROADMAP.md`) targeting both headless QEMU + OVMF verification and real x86_64 UEFI laptops.

---

## Starter Prompt (Copy & Paste to Begin Milestone 1)

> Read AGENTS.md and ROADMAP.md completely before writing any code.
> Let's start **Milestone 1 (M1)** ONLY.
> 1. Inspect the existing `Makefile`, `linker.ld`, and `test_qemu.sh`.
> 2. Create a `.gitignore` (ignoring `build/`, `*.o`, `*.obj`, `*.elf`, `*.EFI`, `*.img`, `*.log`) and implement the freestanding UEFI bootloader (`src/boot/efi_main.c`) and higher-half kernel entry (`src/kernel/kmain.c` + COM1 serial driver) required by Milestone 1 in `ROADMAP.md`.
> 3. Run `make build && make disk && ./test_qemu.sh --mode basic --expect "[PASS] M1"`.
> 4. Fix any compiler warnings or QEMU boot issues until the test script exits 0 with `[PASS] M1` and zero faults.
> 5. Stop after Milestone 1 passes so I can commit to Git before Milestone 2.

---

## 1. Workflow & Milestone Discipline

1. **One Milestone Per Session:** Implement **only** the single milestone requested by the user. Never jump ahead.
2. **Read `ROADMAP.md` First:** Check exact deliverables, hardware invariants, and the `[PASS] M<n>` exit gate.
3. **Mandatory Build-and-Boot Verification Loop:** A milestone is **NOT complete** until ALL of the following pass:
   - `make build` compiles cleanly with zero warnings (`-Wall -Wextra -Werror`).
   - `./test_qemu.sh --mode <mode> --expect "[PASS] M<n>"` exits with status `0`.
   - `build/serial.log` shows the expected telemetry and **zero** unhandled exceptions (`#GP`, `#PF`, `#DF`, `PANIC`, `FATAL`).
   - `build/qemu_debug.log` shows **zero** kernel triple faults.
4. **Existing v1.1 SMP Files:** `ap_trampoline.S`, `smp.h`, and `smp.c` are already included in the root folder as reference/implementation files for Milestone 11 (you may move them under `src/arch/x86_64/` and `include/arch/x86_64/` when starting M11).

---

## 2. Toolchain & Freestanding Compiler Rules

- **Target:** `x86_64-unknown-none-elf` (bare-metal ELF64, System V AMD64 ABI).
- **Mandatory Kernel Flags:**
  ```
  -ffreestanding -fno-stack-protector -fno-stack-check -fno-lto \
  -fno-PIC -mcmodel=kernel -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
  -Wall -Wextra -Werror -std=c11
  ```
- **Freestanding Only:** Only `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, `<stdarg.h>`, `<limits.h>` are allowed.

---

## 3. Non-Negotiable Hardware & Memory Invariants

1. **Higher-Half Kernel:** Virtual base is `0xFFFFFFFF80000000` (`linker.ld`). Convert physical addresses via `vmm_phys_to_hhdm(uint64_t phys)`.
2. **Low-Memory Trampoline Frame (`0x8000`):** PMM must reserve physical page `0x8000` (inside `EfiConventionalMemory`) early during boot for Milestone 11 AP startup.
3. **PML4 Root Below 4 GiB:** Allocate the kernel `PML4` root frame `< 4 GiB` so 32-bit Protected Mode AP startup code can load `CR3` safely.
4. **Packed Hardware Structs:** Every hardware descriptor (GDT, IDT, ACPI MADT/MCFG, PCIe ECAM, NVMe SQE/CQE, GPT header, FAT32 BPB) MUST be `__attribute__((packed))` and validated with `_Static_assert`.
5. **MMIO Attributes & Barriers:** Map Local APIC, HPET, PCIe ECAM, and NVMe BAR0 as **Uncacheable (`UC`)**. Use compiler barriers + `sfence`/`lfence` around DMA doorbells.
6. **Lock-Safe Serial Telemetry:** Guard `COM1 (0x3F8)` logging with an IRQ-saving spinlock before waking AP #1.
7. **Bare-Metal Laptop Storage Guard:** Default `NVME_ALLOW_WRITES=0` (read-only). Never issue NVMe `Write` (`0x01`) unless `NVME_ALLOW_WRITES=1` is set for QEMU disk tests.
8. **Dual APIC Mode:** Check `IA32_APIC_BASE` (MSR `0x1B`) bit 10 (`x2APIC`) first—modern UEFI laptops frequently hand off with x2APIC already enabled.
