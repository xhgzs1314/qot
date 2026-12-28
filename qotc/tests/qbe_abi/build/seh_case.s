.text
.balign 16
.globl qbe_throw
qbe_throw:
	.seh_proc qbe_throw
	endbr64
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $144, %rsp
	.seh_stackalloc 144
	pushq %rsi
	.seh_pushreg %rsi
	pushq %rdi
	.seh_pushreg %rdi
	movaps %xmm6, -16(%rbp)
	movaps %xmm7, -32(%rbp)
	movaps %xmm8, -48(%rbp)
	movaps %xmm9, -64(%rbp)
	movaps %xmm10, -80(%rbp)
	movaps %xmm11, -96(%rbp)
	movaps %xmm12, -112(%rbp)
	movaps %xmm13, -128(%rbp)
	movaps %xmm14, -144(%rbp)
	.seh_endprologue
	movq %rcx, %rdi
	addq $1, %rcx
	movq %rdi, %r9
	addq $2, %r9
	movq %rdi, %rdx
	addq $3, %rdx
	movq %rdi, %r8
	addq $4, %r8
	movq %rdi, %rax
	addq $5, %rax
	movq %rdi, %rsi
	addq $6, %rsi
	addq %r9, %rcx
	addq %r8, %rdx
	addq %rsi, %rax
	addq %rdx, %rcx
	movq %rax, %rsi
	addq %rcx, %rsi
	subq $32, %rsp
	callq throw_helper
	movq %rdi, %rcx
	subq $-32, %rsp
	addq %rsi, %rcx
	addq %rcx, %rax
	popq %rdi
	popq %rsi
	movaps -16(%rbp), %xmm6
	movaps -32(%rbp), %xmm7
	movaps -48(%rbp), %xmm8
	movaps -64(%rbp), %xmm9
	movaps -80(%rbp), %xmm10
	movaps -96(%rbp), %xmm11
	movaps -112(%rbp), %xmm12
	movaps -128(%rbp), %xmm13
	movaps -144(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbe_throw */

.text
.balign 16
.globl qbe_stack
qbe_stack:
	.seh_proc qbe_stack
	endbr64
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $144, %rsp
	.seh_stackalloc 144
	movaps %xmm6, -16(%rbp)
	movaps %xmm7, -32(%rbp)
	movaps %xmm8, -48(%rbp)
	movaps %xmm9, -64(%rbp)
	movaps %xmm10, -80(%rbp)
	movaps %xmm11, -96(%rbp)
	movaps %xmm12, -112(%rbp)
	movaps %xmm13, -128(%rbp)
	movaps %xmm14, -144(%rbp)
	.seh_endprologue
	movq %rdx, %rcx
	subq $32, %rsp
	callq stack_capture
	subq $-32, %rsp
	movaps -16(%rbp), %xmm6
	movaps -32(%rbp), %xmm7
	movaps -48(%rbp), %xmm8
	movaps -64(%rbp), %xmm9
	movaps -80(%rbp), %xmm10
	movaps -96(%rbp), %xmm11
	movaps -112(%rbp), %xmm12
	movaps -128(%rbp), %xmm13
	movaps -144(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbe_stack */

