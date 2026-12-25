.data
.balign 8
.globl qot_clo_fns
qot_clo_fns:
	.quad 0
/* end data */

.data
.balign 8
.globl qotrt_clo_count
qotrt_clo_count:
	.int 0
/* end data */

.data
.balign 8
.globl qotrt_types
qotrt_types:
	.quad 0
	.quad 0
	.quad 0
	.quad 0
/* end data */

.data
.balign 8
.globl qotrt_ntypes
qotrt_ntypes:
	.int 0
/* end data */

.text
.balign 16
qot_f26:
	.seh_proc qot_f26
	endbr64
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $368, %rsp
	.seh_stackalloc 368
	movaps %xmm6, -240(%rbp)
	movaps %xmm7, -256(%rbp)
	movaps %xmm8, -272(%rbp)
	movaps %xmm9, -288(%rbp)
	movaps %xmm10, -304(%rbp)
	movaps %xmm11, -320(%rbp)
	movaps %xmm12, -336(%rbp)
	movaps %xmm13, -352(%rbp)
	movaps %xmm14, -368(%rbp)
	.seh_endprologue
	subq $32, %rsp
	movl $1, %edx
	leaq -224(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	movl $63, %edx
	leaq -208(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	leaq -224(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	subq $32, %rsp
	leaq -208(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -224(%rbp), %rax
	movq %rax, -48(%rbp)
	movq -216(%rbp), %rax
	movq %rax, -40(%rbp)
	movq -208(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -200(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $2, %r9d
	leaq -48(%rbp), %r8
	leaq -192(%rbp), %rdx
	movl $22, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -224(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -208(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -192(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -192(%rbp), %rax
	movq %rax, -48(%rbp)
	movq -184(%rbp), %rax
	movq %rax, -40(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -48(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -192(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movsd "Lfp0"(%rip), %xmm1
	leaq -176(%rbp), %rcx
	callq qotmir_const_num
	subq $-32, %rsp
	subq $32, %rsp
	leaq -160(%rbp), %r8
	leaq -176(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_unary
	subq $-32, %rsp
	subq $32, %rsp
	leaq -160(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -160(%rbp), %rax
	movq %rax, -48(%rbp)
	movq -152(%rbp), %rax
	movq %rax, -40(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -48(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -176(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -160(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movl $1, %edx
	leaq -144(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	movl $63, %edx
	leaq -128(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	leaq -144(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	subq $32, %rsp
	leaq -128(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -144(%rbp), %rax
	movq %rax, -48(%rbp)
	movq -136(%rbp), %rax
	movq %rax, -40(%rbp)
	movq -128(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -120(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $2, %r9d
	leaq -48(%rbp), %r8
	leaq -112(%rbp), %rdx
	movl $22, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -144(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -128(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movsd "Lfp0"(%rip), %xmm1
	leaq -96(%rbp), %rcx
	callq qotmir_const_num
	subq $-32, %rsp
	subq $32, %rsp
	leaq -80(%rbp), %r8
	leaq -96(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_unary
	subq $-32, %rsp
	subq $32, %rsp
	leaq -64(%rbp), %r9
	leaq -80(%rbp), %r8
	leaq -112(%rbp), %rdx
	movl $11, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -64(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -64(%rbp), %rax
	movq %rax, -48(%rbp)
	movq -56(%rbp), %rax
	movq %rax, -40(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -48(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -112(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -96(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -80(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -64(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	movaps -240(%rbp), %xmm6
	movaps -256(%rbp), %xmm7
	movaps -272(%rbp), %xmm8
	movaps -288(%rbp), %xmm9
	movaps -304(%rbp), %xmm10
	movaps -320(%rbp), %xmm11
	movaps -336(%rbp), %xmm12
	movaps -352(%rbp), %xmm13
	movaps -368(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qot_f26 */

.text
.balign 16
qotrt_init_consts:
	.seh_proc qotrt_init_consts
	endbr64
	.seh_endprologue
	ret
	.seh_endproc
/* end function qotrt_init_consts */

.text
.balign 16
.globl main
main:
	.seh_proc main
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
	subq $32, %rsp
	callq qotrt_init_args
	subq $-32, %rsp
	subq $32, %rsp
	callq qotrt_init_limits
	subq $-32, %rsp
	subq $32, %rsp
	callq qotrt_init_consts
	subq $-32, %rsp
	subq $32, %rsp
	callq qot_f26
	subq $-32, %rsp
	movl $0, %eax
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
/* end function main */

/* floating point constants */
.section .rodata
.p2align 3
Lfp0:
	.quad 4890909195324358656 /* 9223372036854775808.000000 */

