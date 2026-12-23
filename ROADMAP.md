# ROADMAP.md — 12-Milestone Bare-Metal x86_64 OS Specification

Target platforms: **QEMU (`q35` + OVMF UEFI)** for automated testing and **real x86_64 UEFI laptops** (hybrid P/E-core Intel/AMD laptops with x2APIC and PCIe NVMe SSDs).

Each milestone has an explicit serial **Exit Gate** verified by `./test_qemu.sh`.

---

## Milestone 1 (M1): UEFI Boot Handoff, Higher-Half Entry & Serial Telemetry
- **Deliverables:** `BOOTX64.EFI` obtaining Memory Map, ACPI RSDP, and GOP Framebuffer, calling `ExitBootServices()`, jumping to higher-half `kmain()`; `COM1 (0x3F8)` 115200 8N1 serial driver + `klog()`.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M1"`

## Milestone 2 (M2): GDT, TSS (IST Stacks), IDT & Exception Handlers
- **Deliverables:** 64-bit GDT + 16-byte TSS descriptor (`lgdt`/`ltr`), dedicated IST1 (`#DF`), IST2 (`#NMI`), IST3 (`#MC`), 256-entry IDT with assembly ISR stubs and register panic dumper.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M2"`

## Milestone 3 (M3): Physical Memory Manager (PMM)
- **Deliverables:** 4 KiB page-frame allocator over UEFI `EfiConventionalMemory`, explicitly reserving physical page `0x8000` for M11 AP trampoline, plus `pmm_alloc_frame()`, `pmm_alloc_frame_below_4g()`, `pmm_alloc_contiguous(n)`, `pmm_free_frame()`.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M3"`

## Milestone 4 (M4): 4-Level VMM, MMIO Mapping & Kernel Heap
- **Deliverables:** 4-level paging (`PML4` root `< 4 GiB`), Higher-Half Direct Map (`vmm_phys_to_hhdm`), Uncacheable MMIO mapping (`vmm_map_mmio_uc`), temporary identity mapping (`vmm_map_identity_4k`/`vmm_unmap_identity_4k`), and kernel heap (`kmalloc`/`kfree`).
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M4"`

## Milestone 5 (M5): ACPI Table Parsing & Calibrated Hardware Timer
- **Deliverables:** Checksum-validated RSDP -> XSDT/RSDT parser extracting MADT (Local APIC Type `0`, x2APIC Type `9`, I/O APIC Type `1`, ISO Type `2`), MCFG (PCIe ECAM), FADT, and HPET; calibrated `timer_delay_us(us)`.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M5"`

## Milestone 6 (M6): Local APIC / x2APIC & I/O APIC Interrupts
- **Deliverables:** Mask legacy 8259 PIC; detect pre-enabled `x2APIC` via `IA32_APIC_BASE` MSR (`0x1B`); support both xAPIC MMIO and x2APIC MSR paths; enable SVR (`0xFF`), calibrate LAPIC timer, and configure I/O APIC redirections.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M6"`

## Milestone 7 (M7): Framebuffer Console & Input Subsystem
- **Deliverables:** Linear GOP framebuffer text console (8x16 font, scrolling, mirrored `klog()`) and IRQ-driven PS/2 keyboard ring buffer.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M7"`

## Milestone 8 (M8): Preemptive Multitasking & Synchronization
- **Deliverables:** Kernel threads (`kthread_t`), LAPIC-driven round-robin scheduler, callee-saved context switch, and IRQ-saving ticket spinlocks guarding `klog()`, PMM, and scheduler queues.
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M8"`

## Milestone 9 (M9): User Mode (Ring 3), SYSCALL/SYSRET & ELF64 Loader
- **Deliverables:** `IA32_STAR`/`LSTAR`/`FMASK`/`EFER.SCE` fast syscalls, per-CPU `swapgs` kernel stack handoff, and minimal ELF64 loader running an embedded Ring-3 test binary (`sys_write`, `sys_exit`).
- **Verify:** `./test_qemu.sh --mode basic --expect "[PASS] M9"`

## Milestone 10 (M10): PCIe ECAM Enumerator & MSI/MSI-X Infrastructure
- **Deliverables:** PCIe ECAM scanner via ACPI `MCFG` (with `0xCF8`/`0xCFC` fallback), capability walker (PM `0x01`, MSI `0x05`, MSI-X `0x11`), and Intel VMD diagnostic banner for laptops hiding NVMe drives behind VMD.
- **Verify:** `./test_qemu.sh --mode nvme --expect "[PASS] M10"`

## Milestone 11 (M11 / v1.1): Real x86_64 SMP Wakeup & Native PCIe NVMe Driver
- **Track A (SMP):** 16-bit Real-Mode -> 32-bit Protected-Mode -> 64-bit Long-Mode trampoline (`ap_trampoline.S`) at `0x8000`, dual xAPIC/x2APIC INIT-SIPI-SIPI (`smp.h`, `smp.c`), per-core GDT/TSS/IDT/`GS_BASE`/SSE/LAPIC, and identity-map teardown.
- **Track B (NVMe):** PCI Bus Master + Memory Space enable, `INTx` disable, `D0` power check, `UC` BAR0 map, spec controller reset (`CC.EN`/`CSTS.RDY`), Admin SQ/CQ, `Identify Controller/Active NSIDs/Namespace`, `Set Features (Num Queues)`, I/O SQ/CQ creation, multi-page PRP1/PRP2 + PRP List builder respecting `MDTS`, MSI-X routing + polling fallback, `NVME_ALLOW_WRITES=0` guard, and 1:1 per-core queue affinity.
- **Verify:**
  - `./test_qemu.sh --mode smp-xapic --expect "[PASS] M11-SMP"`
  - `./test_qemu.sh --mode smp-x2apic --expect "[PASS] M11-SMP"`
  - `./test_qemu.sh --mode full --expect "[PASS] M11"`

## Milestone 12 (M12 / v1.2): GPT Partitioning, FAT32 Filesystem & Kernel Shell
- **Deliverables:** Unified `block_device_t` wrapper over NVMe, CRC32-verified GPT parser, FAT32 driver reading `/HELLO.TXT` (and guarded writes when `NVME_ALLOW_WRITES=1`), and interactive shell (`help`, `cpuinfo`, `lspci`, `lsblk`, `ls`, `cat`, `reboot`).
- **Verify:** `./test_qemu.sh --mode full --expect "[PASS] M12"`
