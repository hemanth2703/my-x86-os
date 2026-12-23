.section .text
.global idt_load
.type idt_load,@function
idt_load:
    lidt (%rdi)
    ret

.macro ISR_NOERROR vector
.global isr_stub_\vector
.type isr_stub_\vector,@function
isr_stub_\vector:
    pushq $0
    pushq $\vector
    jmp isr_common
.endm

.macro ISR_ERROR vector
.global isr_stub_\vector
.type isr_stub_\vector,@function
isr_stub_\vector:
    pushq $\vector
    jmp isr_common
.endm

ISR_NOERROR 0
ISR_NOERROR 1
ISR_NOERROR 2
ISR_NOERROR 3
ISR_NOERROR 4
ISR_NOERROR 5
ISR_NOERROR 6
ISR_NOERROR 7
ISR_ERROR 8
ISR_NOERROR 9
ISR_ERROR 10
ISR_ERROR 11
ISR_ERROR 12
ISR_ERROR 13
ISR_ERROR 14
ISR_NOERROR 15
ISR_NOERROR 16
ISR_ERROR 17
ISR_NOERROR 18
ISR_NOERROR 19
ISR_NOERROR 20
ISR_ERROR 21
ISR_NOERROR 22
ISR_NOERROR 23
ISR_NOERROR 24
ISR_NOERROR 25
ISR_NOERROR 26
ISR_NOERROR 27
ISR_NOERROR 28
ISR_ERROR 29
ISR_ERROR 30
ISR_NOERROR 31

.type isr_common,@function
.global isr_common
isr_common:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, %rdi
    movq %rsp, %r12
    andq $-16, %rsp
    cld
    call isr_dispatch
    movq %r12, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp
    iretq

.altmacro
.macro ISR_RESERVED vector
.global isr_stub_\vector
.type isr_stub_\vector,@function
isr_stub_\vector:
    pushq $0
    pushq $\vector
    jmp isr_common
.endm

.set RESERVED_VECTOR, 32
.rept 224
ISR_RESERVED %RESERVED_VECTOR
.set RESERVED_VECTOR, RESERVED_VECTOR + 1
.endr

.section .rodata
.global isr_stub_table
.align 8
isr_stub_table:
    .quad isr_stub_0
    .quad isr_stub_1
    .quad isr_stub_2
    .quad isr_stub_3
    .quad isr_stub_4
    .quad isr_stub_5
    .quad isr_stub_6
    .quad isr_stub_7
    .quad isr_stub_8
    .quad isr_stub_9
    .quad isr_stub_10
    .quad isr_stub_11
    .quad isr_stub_12
    .quad isr_stub_13
    .quad isr_stub_14
    .quad isr_stub_15
    .quad isr_stub_16
    .quad isr_stub_17
    .quad isr_stub_18
    .quad isr_stub_19
    .quad isr_stub_20
    .quad isr_stub_21
    .quad isr_stub_22
    .quad isr_stub_23
    .quad isr_stub_24
    .quad isr_stub_25
    .quad isr_stub_26
    .quad isr_stub_27
    .quad isr_stub_28
    .quad isr_stub_29
    .quad isr_stub_30
    .quad isr_stub_31
    .altmacro
    .macro TABLE_ENTRY number
    .quad isr_stub_\number
    .endm
    .set TABLE_VECTOR, 32
    .rept 224
    TABLE_ENTRY %TABLE_VECTOR
    .set TABLE_VECTOR, TABLE_VECTOR + 1
    .endr

.section .note.GNU-stack,"",@progbits
