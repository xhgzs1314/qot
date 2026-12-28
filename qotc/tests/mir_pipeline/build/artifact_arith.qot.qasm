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

.data
.balign 8
qstr2:
	.ascii "no"
	.byte 0
/* end data */

.data
.balign 8
qstr3:
	.ascii "yes"
	.byte 0
/* end data */

.data
.balign 8
qstr1:
	.ascii "s="
	.byte 0
/* end data */

.data
.balign 8
qstr0:
	.ascii "p="
	.byte 0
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
	subq $560, %rsp
	.seh_stackalloc 560
	movaps %xmm6, -432(%rbp)
	movaps %xmm7, -448(%rbp)
	movaps %xmm8, -464(%rbp)
	movaps %xmm9, -480(%rbp)
	movaps %xmm10, -496(%rbp)
	movaps %xmm11, -512(%rbp)
	movaps %xmm12, -528(%rbp)
	movaps %xmm13, -544(%rbp)
	movaps %xmm14, -560(%rbp)
	.seh_endprologue
	subq $32, %rsp
	leaq -368(%rbp), %rcx
	callq qotmir_const_null
	subq $-32, %rsp
	subq $32, %rsp
	leaq -368(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -368(%rbp), %rax
	movq %rax, -416(%rbp)
	movq -360(%rbp), %rax
	movq %rax, -408(%rbp)
	subq $32, %rsp
	leaq -352(%rbp), %rcx
	callq qotmir_const_null
	subq $-32, %rsp
	subq $32, %rsp
	leaq -352(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -352(%rbp), %rax
	movq %rax, -400(%rbp)
	movq -344(%rbp), %rax
	movq %rax, -392(%rbp)
	subq $32, %rsp
	leaq -336(%rbp), %rcx
	callq qotmir_const_null
	subq $-32, %rsp
	subq $32, %rsp
	leaq -336(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -336(%rbp), %rax
	movq %rax, -384(%rbp)
	movq -328(%rbp), %rax
	movq %rax, -376(%rbp)
	subq $32, %rsp
	movl $10, %edx
	leaq -320(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	leaq -320(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	subq $32, %rsp
	leaq -416(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	movq -320(%rbp), %rax
	movq %rax, -416(%rbp)
	movq -312(%rbp), %rax
	movq %rax, -408(%rbp)
	subq $32, %rsp
	movl $3, %edx
	leaq -304(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	leaq -304(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	subq $32, %rsp
	leaq -400(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	movq -304(%rbp), %rax
	movq %rax, -400(%rbp)
	movq -296(%rbp), %rax
	movq %rax, -392(%rbp)
	subq $32, %rsp
	leaq -288(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -288(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -288(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -280(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -384(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -368(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -352(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -336(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -320(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -304(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -288(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -272(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $2, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -272(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -272(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -264(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -272(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -256(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $3, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -256(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -256(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -248(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -256(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -240(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $4, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -240(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -240(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -232(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -240(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -224(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $5, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -224(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -224(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -216(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -224(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movl $2, %r8d
	leaq qstr0(%rip), %rdx
	leaq -208(%rbp), %rcx
	callq qotmir_const_str
	subq $-32, %rsp
	subq $32, %rsp
	leaq -192(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $7, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -176(%rbp), %r9
	leaq -192(%rbp), %r8
	leaq -208(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -176(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -176(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -168(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -208(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -192(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -176(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movl $2, %r8d
	leaq qstr1(%rip), %rdx
	leaq -160(%rbp), %rcx
	callq qotmir_const_str
	subq $-32, %rsp
	subq $32, %rsp
	movl $10, %edx
	leaq -144(%rbp), %rcx
	callq qotmir_const_int
	subq $-32, %rsp
	subq $32, %rsp
	leaq -128(%rbp), %r9
	leaq -144(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $11, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -112(%rbp), %r9
	leaq -128(%rbp), %r8
	leaq -160(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -112(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -112(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -104(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -160(%rbp), %rcx
	callq qotmir_release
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
	leaq -112(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -96(%rbp), %r9
	leaq -400(%rbp), %r8
	leaq -416(%rbp), %rdx
	movl $7, %ecx
	callq qotmir_arith
	subq $-32, %rsp
	subq $32, %rsp
	leaq -96(%rbp), %rcx
	callq qotmir_truthy
	subq $-32, %rsp
	cmpl $1, %eax
	jz Lbb2
	subq $32, %rsp
	leaq -416(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -400(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -96(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movl $2, %r8d
	leaq qstr2(%rip), %rdx
	leaq -48(%rbp), %rcx
	callq qotmir_const_str
	subq $-32, %rsp
	subq $32, %rsp
	leaq -48(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -48(%rbp), %rax
	movq %rax, -80(%rbp)
	movq -40(%rbp), %rax
	movq %rax, -72(%rbp)
	subq $32, %rsp
	leaq -48(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	jmp Lbb3
Lbb2:
	subq $32, %rsp
	leaq -416(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -400(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -96(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	movl $3, %r8d
	leaq qstr3(%rip), %rdx
	leaq -64(%rbp), %rcx
	callq qotmir_const_str
	subq $-32, %rsp
	subq $32, %rsp
	leaq -64(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -64(%rbp), %rax
	movq %rax, -80(%rbp)
	movq -56(%rbp), %rax
	movq %rax, -72(%rbp)
	subq $32, %rsp
	leaq -64(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
Lbb3:
	subq $32, %rsp
	leaq -80(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -80(%rbp), %rax
	movq %rax, -384(%rbp)
	movq -72(%rbp), %rax
	movq %rax, -376(%rbp)
	subq $32, %rsp
	leaq -384(%rbp), %rcx
	callq qotmir_retain
	subq $-32, %rsp
	movq -384(%rbp), %rax
	movq %rax, -32(%rbp)
	movq -376(%rbp), %rax
	movq %rax, -24(%rbp)
	subq $32, %rsp
	movl $1, %r9d
	leaq -32(%rbp), %r8
	leaq -16(%rbp), %rdx
	movl $1, %ecx
	callq qotmir_builtin
	subq $-32, %rsp
	subq $32, %rsp
	leaq -384(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	subq $32, %rsp
	leaq -80(%rbp), %rcx
	callq qotmir_release
	subq $-32, %rsp
	movaps -432(%rbp), %xmm6
	movaps -448(%rbp), %xmm7
	movaps -464(%rbp), %xmm8
	movaps -480(%rbp), %xmm9
	movaps -496(%rbp), %xmm10
	movaps -512(%rbp), %xmm11
	movaps -528(%rbp), %xmm12
	movaps -544(%rbp), %xmm13
	movaps -560(%rbp), %xmm14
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

