.text
.balign 16
.globl qbeprint0
qbeprint0:
	.seh_proc qbeprint0
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rcx, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $24, %rax
	movq %rax, -32(%rbp)
Lbb1:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb5
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb4
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb1
Lbb4:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb1
Lbb5:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint0 */

.text
.balign 16
.globl qbecall0
qbecall0:
	.seh_proc qbecall0
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq %rbp, %rax
	addq $24, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall0 */

.text
.balign 16
.globl qbeprint1
qbeprint1:
	.seh_proc qbeprint1
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rdx, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $32, %rax
	movq %rax, -32(%rbp)
Lbb10:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb14
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb13
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb10
Lbb13:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb10
Lbb14:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint1 */

.text
.balign 16
.globl qbecall1
qbecall1:
	.seh_proc qbecall1
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq %rdx, %rcx
	movq %rbp, %rax
	addq $32, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall1 */

.text
.balign 16
.globl qbeprint2
qbeprint2:
	.seh_proc qbeprint2
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rdx, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $32, %rax
	movq %rax, -32(%rbp)
Lbb19:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb23
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb22
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb19
Lbb22:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb19
Lbb23:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint2 */

.text
.balign 16
.globl qbecall2
qbecall2:
	.seh_proc qbecall2
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq %rdx, %rcx
	movq %rbp, %rax
	addq $32, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall2 */

.text
.balign 16
.globl qbeprint3
qbeprint3:
	.seh_proc qbeprint3
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movq 48(%rbp), %rax
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rax, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $56, %rax
	movq %rax, -32(%rbp)
Lbb28:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb32
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb31
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb28
Lbb31:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb28
Lbb32:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint3 */

.text
.balign 16
.globl qbecall3
qbecall3:
	.seh_proc qbecall3
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq 48(%rbp), %rax
	movq %rax, %rcx
	movq %rbp, %rax
	addq $56, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall3 */

.text
.balign 16
.globl qbeprint4
qbeprint4:
	.seh_proc qbeprint4
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movq 64(%rbp), %rax
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rax, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $72, %rax
	movq %rax, -32(%rbp)
Lbb37:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb41
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb40
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb37
Lbb40:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb37
Lbb41:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint4 */

.text
.balign 16
.globl qbecall4
qbecall4:
	.seh_proc qbecall4
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq 64(%rbp), %rcx
	movq %rbp, %rax
	addq $72, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall4 */

.text
.balign 16
.globl qbeprint5
qbeprint5:
	.seh_proc qbeprint5
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movq 112(%rbp), %rax
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rax, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $120, %rax
	movq %rax, -32(%rbp)
Lbb46:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb50
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb49
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb46
Lbb49:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb46
Lbb50:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint5 */

.text
.balign 16
.globl qbecall5
qbecall5:
	.seh_proc qbecall5
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq 112(%rbp), %rax
	movq %rax, %rcx
	movq %rbp, %rax
	addq $120, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall5 */

.text
.balign 16
.globl qbeprint6
qbeprint6:
	.seh_proc qbeprint6
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movq 176(%rbp), %rax
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rax, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $184, %rax
	movq %rax, -32(%rbp)
Lbb55:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb59
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb58
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb55
Lbb58:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb55
Lbb59:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint6 */

.text
.balign 16
.globl qbecall6
qbecall6:
	.seh_proc qbecall6
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq 176(%rbp), %rax
	movq %rax, %rcx
	movq %rbp, %rax
	addq $184, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall6 */

.text
.balign 16
.globl qbeprint7
qbeprint7:
	.seh_proc qbeprint7
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $200, %rsp
	.seh_stackalloc 200
	pushq %rsi
	.seh_pushreg %rsi
	movaps %xmm6, -64(%rbp)
	movaps %xmm7, -80(%rbp)
	movaps %xmm8, -96(%rbp)
	movaps %xmm9, -112(%rbp)
	movaps %xmm10, -128(%rbp)
	movaps %xmm11, -144(%rbp)
	movaps %xmm12, -160(%rbp)
	movaps %xmm13, -176(%rbp)
	movaps %xmm14, -192(%rbp)
	.seh_endprologue
	movq 88(%rbp), %rax
	movl $2122789, -40(%rbp)
	movl $2123557, -44(%rbp)
	movl $0, -36(%rbp)
	movq %rax, %rsi
	addq $1, %rsi
	movq %rbp, %rax
	addq $96, %rax
	movq %rax, -32(%rbp)
Lbb64:
	movsbl (%rsi), %eax
	cmpl $0, %eax
	jz Lbb68
	cmpl $103, %eax
	setz %al
	movzbl %al, %eax
	addq $3, %rsi
	cmpl $0, %eax
	jnz Lbb67
	movq -32(%rbp), %rax
	movl (%rax), %edx
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -40(%rbp), %rcx
	callq printf
	subq $-32, %rsp
	jmp Lbb64
Lbb67:
	movq -32(%rbp), %rax
	movsd (%rax), %xmm1
	addq $8, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -44(%rbp), %rcx
	movq %xmm1, %rdx
	callq printf
	subq $-32, %rsp
	jmp Lbb64
Lbb68:
	subq $32, %rsp
	leaq -36(%rbp), %rcx
	callq puts
	subq $-32, %rsp
	popq %rsi
	movaps -64(%rbp), %xmm6
	movaps -80(%rbp), %xmm7
	movaps -96(%rbp), %xmm8
	movaps -112(%rbp), %xmm9
	movaps -128(%rbp), %xmm10
	movaps -144(%rbp), %xmm11
	movaps -160(%rbp), %xmm12
	movaps -176(%rbp), %xmm13
	movaps -192(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbeprint7 */

.text
.balign 16
.globl qbecall7
qbecall7:
	.seh_proc qbecall7
	endbr64
	movq %rcx, 0x8(%rsp)
	movq %rdx, 0x10(%rsp)
	movq %r8, 0x18(%rsp)
	movq %r9, 0x20(%rsp)
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $176, %rsp
	.seh_stackalloc 176
	movaps %xmm6, -48(%rbp)
	movaps %xmm7, -64(%rbp)
	movaps %xmm8, -80(%rbp)
	movaps %xmm9, -96(%rbp)
	movaps %xmm10, -112(%rbp)
	movaps %xmm11, -128(%rbp)
	movaps %xmm12, -144(%rbp)
	movaps %xmm13, -160(%rbp)
	movaps %xmm14, -176(%rbp)
	.seh_endprologue
	movq 88(%rbp), %rax
	movq %rax, %rcx
	movq %rbp, %rax
	addq $96, %rax
	movq %rax, -32(%rbp)
	subq $32, %rsp
	leaq -32(%rbp), %rdx
	callq print
	subq $-32, %rsp
	movaps -48(%rbp), %xmm6
	movaps -64(%rbp), %xmm7
	movaps -80(%rbp), %xmm8
	movaps -96(%rbp), %xmm9
	movaps -112(%rbp), %xmm10
	movaps -128(%rbp), %xmm11
	movaps -144(%rbp), %xmm12
	movaps -160(%rbp), %xmm13
	movaps -176(%rbp), %xmm14
	leave
	ret
	.seh_endproc
/* end function qbecall7 */

