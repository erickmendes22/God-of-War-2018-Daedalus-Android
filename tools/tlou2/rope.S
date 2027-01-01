# SPDX-License-Identifier: GPL-2.0-or-later
# Guest-side adapter, based on the bounded CPU solver in the Linux ARM launcher.
# Enter with the original floating point comparison flags. Preserve the frame,
# pointer to the current points (rax) and byte index (r13).
.text
.global bounded
bounded:
    ja complete
    subl $1,(%rsp)
    jnz retry
    # Test the exponent of each of XYZ. W carries auxiliary data.
    .irp k,0,4,8
    movl \k(%rax,%r13),%esi
    andl $0x7f800000,%esi
    cmpl $0x7f800000,%esi
    je recover
    .endr
    jmp complete
recover:
    movq 0x1c8(%rdi),%rdx
    testq %rdx,%rdx
    jz complete
    .irp k,0,4,8
    movl \k(%rdx,%r13),%esi
    andl $0x7f800000,%esi
    cmpl $0x7f800000,%esi
    je complete
    .endr
    movq (%rdx,%r13),%rsi
    movq %rsi,(%rax,%r13)
    movq 8(%rdx,%r13),%rsi
    movq %rsi,8(%rax,%r13)
complete:
    addq $16,%rsp
    jmp rope_next
retry:
    jmp rope_continue
