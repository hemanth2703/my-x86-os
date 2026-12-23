.text
.global thread_context_switch
.type thread_context_switch, @function
thread_context_switch:
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    ret
.size thread_context_switch, .-thread_context_switch
.section .note.GNU-stack,"",@progbits
