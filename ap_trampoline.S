/* ap_trampoline.S — x86_64 AP Real-Mode -> Protected-Mode -> Long-Mode Trampoline */
.intel_syntax noprefix

.equ TRAMPOLINE_PHYS, 0x8000
.equ MAILBOX_OFFSET,  0x0F00
.equ MAILBOX_PHYS,    (TRAMPOLINE_PHYS + MAILBOX_OFFSET)

.equ MB_PML4_PHYS,    0x00
.equ MB_STACK_TOP,    0x08
.equ MB_ENTRY_FN,     0x10
.equ MB_CPU_INDEX,    0x18
.equ MB_APIC_ID,      0x1C
.equ MB_AP_READY,     0x20
.equ MB_EFER_FLAGS,   0x24

.equ SEL_CODE32,      0x08
.equ SEL_DATA32,      0x10
.equ SEL_CODE64,      0x18
.equ SEL_DATA64,      0x20

.section .rodata
.balign 16
.global ap_trampoline_start
.global ap_trampoline_end

ap_trampoline_start:
.code16
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    lgdt [TRAMPOLINE_PHYS + (ap_gdt_ptr - ap_trampoline_start)]
    mov eax, cr0
    or  eax, 1
    mov cr0, eax
    .byte 0xEA
    .word TRAMPOLINE_PHYS + (ap_pm32 - ap_trampoline_start)
    .word SEL_CODE32

.code32
.balign 16
ap_pm32:
    mov ax, SEL_DATA32
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov eax, cr4
    or  eax, (1 << 5)
    mov cr4, eax
    mov eax, dword ptr [MAILBOX_PHYS + MB_PML4_PHYS]
    mov cr3, eax
    mov ecx, 0xC0000080
    rdmsr
    or  eax, dword ptr [MAILBOX_PHYS + MB_EFER_FLAGS]
    wrmsr
    mov eax, cr0
    and eax, ~((1 << 30) | (1 << 29))
    or  eax, (1 << 31) | (1 << 16)
    mov cr0, eax
    .byte 0xEA
    .long TRAMPOLINE_PHYS + (ap_lm64 - ap_trampoline_start)
    .word SEL_CODE64

.code64
.balign 16
ap_lm64:
    mov ax, SEL_DATA64
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax
    mov rax, MAILBOX_PHYS
    mov rsp, qword ptr [rax + MB_STACK_TOP]
    and rsp, -16
    xor rbp, rbp
    mov edi, dword ptr [rax + MB_CPU_INDEX]
    mov esi, dword ptr [rax + MB_APIC_ID]
    mov rdx, qword ptr [rax + MB_ENTRY_FN]
    call rdx
.Lap_halt:
    cli
    hlt
    jmp .Lap_halt

.balign 16
ap_gdt_start:
    .quad 0x0000000000000000
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt_end:

ap_gdt_ptr:
    .word (ap_gdt_end - ap_gdt_start - 1)
    .long TRAMPOLINE_PHYS + (ap_gdt_start - ap_trampoline_start)

ap_trampoline_end:
