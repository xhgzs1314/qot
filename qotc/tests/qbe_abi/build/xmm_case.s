.text
.balign 16
.globl qbe_xmm
qbe_xmm:
	.seh_proc qbe_xmm
	endbr64
	pushq %rbp
	.seh_pushreg %rbp
	movq %rsp, %rbp
	.seh_setframe %rbp, 0
	subq $80, %rsp
	.seh_stackalloc 80
	movaps %xmm6, -16(%rbp)
	movaps %xmm7, -32(%rbp)
	movaps %xmm8, -48(%rbp)
	movaps %xmm9, -64(%rbp)
	movaps %xmm15, -80(%rbp)
	.seh_endprologue
	movl $0, %eax
	movsd "Lfp9"(%rip), %xmm9
	movsd "Lfp8"(%rip), %xmm8
	movsd "Lfp7"(%rip), %xmm7
	movsd "Lfp6"(%rip), %xmm6
	movsd "Lfp5"(%rip), %xmm5
	movsd "Lfp4"(%rip), %xmm4
	movsd "Lfp3"(%rip), %xmm3
	movsd "Lfp2"(%rip), %xmm2
	movsd "Lfp1"(%rip), %xmm1
	movsd "Lfp0"(%rip), %xmm0
Lbb2:
	addsd "Lfp14"(%rip), %xmm0
	addsd "Lfp13"(%rip), %xmm1
	subsd "Lfp12"(%rip), %xmm2
	mulsd "Lfp11"(%rip), %xmm3
	divsd "Lfp10"(%rip), %xmm4
	addsd %xmm0, %xmm5
	subsd %xmm1, %xmm6
	mulsd %xmm2, %xmm7
	divsd %xmm3, %xmm8
	addsd %xmm4, %xmm9
	addl $1, %eax
	cmpl %ecx, %eax
	jl Lbb2
	movsd %xmm4, %xmm15
	movsd %xmm0, %xmm4
	movsd %xmm15, %xmm0
	addsd %xmm4, %xmm1
	movsd %xmm2, %xmm4
	addsd %xmm3, %xmm4
	movsd %xmm0, %xmm2
	addsd %xmm5, %xmm2
	movsd %xmm6, %xmm3
	addsd %xmm7, %xmm3
	movsd %xmm8, %xmm0
	addsd %xmm9, %xmm0
	addsd %xmm4, %xmm1
	addsd %xmm3, %xmm2
	addsd %xmm2, %xmm1
	addsd %xmm1, %xmm0
	movaps -16(%rbp), %xmm6
	movaps -32(%rbp), %xmm7
	movaps -48(%rbp), %xmm8
	movaps -64(%rbp), %xmm9
	movaps -80(%rbp), %xmm15
	leave
	ret
	.seh_endproc
/* end function qbe_xmm */

/* floating point constants */
.section .rodata
.p2align 3
Lfp0:
	.quad 4607632778762754458 /* 1.100000 */

.section .rodata
.p2align 3
Lfp1:
	.quad 4608083138725491507 /* 1.200000 */

.section .rodata
.p2align 3
Lfp2:
	.quad 4608533498688228557 /* 1.300000 */

.section .rodata
.p2align 3
Lfp3:
	.quad 4608983858650965606 /* 1.400000 */

.section .rodata
.p2align 3
Lfp4:
	.quad 4609434218613702656 /* 1.500000 */

.section .rodata
.p2align 3
Lfp5:
	.quad 4609884578576439706 /* 1.600000 */

.section .rodata
.p2align 3
Lfp6:
	.quad 4610334938539176755 /* 1.700000 */

.section .rodata
.p2align 3
Lfp7:
	.quad 4610785298501913805 /* 1.800000 */

.section .rodata
.p2align 3
Lfp8:
	.quad 4611235658464650854 /* 1.900000 */

.section .rodata
.p2align 3
Lfp9:
	.quad 4611686018427387904 /* 2.000000 */

.section .rodata
.p2align 3
Lfp10:
	.quad 4607182419250377371 /* 1.000000 */

.section .rodata
.p2align 3
Lfp11:
	.quad 4607186816846528512 /* 1.000977 */

.section .rodata
.p2align 3
Lfp12:
	.quad 4593671619917905920 /* 0.125000 */

.section .rodata
.p2align 3
Lfp13:
	.quad 4598175219545276416 /* 0.250000 */

.section .rodata
.p2align 3
Lfp14:
	.quad 4602678819172646912 /* 0.500000 */

