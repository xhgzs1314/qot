/* Win64 XMM6-XMM15 callee-saved probe.
 * probe_call_check loads 128-bit sentinels into XMM6..XMM15, calls the
 * QBE-compiled qbe_xmm(4), stores the resulting XMM6..XMM15 + XMM0 return
 * value, then restores the caller's XMM registers.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

extern double qbe_xmm(int n);

extern void probe_call_check(void *fn, unsigned char *out);

__asm__(
".text\n"
".globl probe_call_check\n"
"probe_call_check:\n"
"	pushq %rbp\n"
"	movq %rsp, %rbp\n"
"	subq $256, %rsp\n"
"	movaps %xmm6, -16(%rbp)\n"
"	movaps %xmm7, -32(%rbp)\n"
"	movaps %xmm8, -48(%rbp)\n"
"	movaps %xmm9, -64(%rbp)\n"
"	movaps %xmm10, -80(%rbp)\n"
"	movaps %xmm11, -96(%rbp)\n"
"	movaps %xmm12, -112(%rbp)\n"
"	movaps %xmm13, -128(%rbp)\n"
"	movaps %xmm14, -144(%rbp)\n"
"	movaps %xmm15, -160(%rbp)\n"
"	movq %rcx, -168(%rbp)\n"
"	movq %rdx, -176(%rbp)\n"
"	movaps probe_sentinels+0(%rip), %xmm6\n"
"	movaps probe_sentinels+16(%rip), %xmm7\n"
"	movaps probe_sentinels+32(%rip), %xmm8\n"
"	movaps probe_sentinels+48(%rip), %xmm9\n"
"	movaps probe_sentinels+64(%rip), %xmm10\n"
"	movaps probe_sentinels+80(%rip), %xmm11\n"
"	movaps probe_sentinels+96(%rip), %xmm12\n"
"	movaps probe_sentinels+112(%rip), %xmm13\n"
"	movaps probe_sentinels+128(%rip), %xmm14\n"
"	movaps probe_sentinels+144(%rip), %xmm15\n"
"	movl $4, %ecx\n"
"	movq -168(%rbp), %rax\n"
"	call *%rax\n"
"	movq -176(%rbp), %rdx\n"
"	movaps %xmm6, 0(%rdx)\n"
"	movaps %xmm7, 16(%rdx)\n"
"	movaps %xmm8, 32(%rdx)\n"
"	movaps %xmm9, 48(%rdx)\n"
"	movaps %xmm10, 64(%rdx)\n"
"	movaps %xmm11, 80(%rdx)\n"
"	movaps %xmm12, 96(%rdx)\n"
"	movaps %xmm13, 112(%rdx)\n"
"	movaps %xmm14, 128(%rdx)\n"
"	movaps %xmm15, 144(%rdx)\n"
"	movsd %xmm0, 160(%rdx)\n"
"	movaps -16(%rbp), %xmm6\n"
"	movaps -32(%rbp), %xmm7\n"
"	movaps -48(%rbp), %xmm8\n"
"	movaps -64(%rbp), %xmm9\n"
"	movaps -80(%rbp), %xmm10\n"
"	movaps -96(%rbp), %xmm11\n"
"	movaps -112(%rbp), %xmm12\n"
"	movaps -128(%rbp), %xmm13\n"
"	movaps -144(%rbp), %xmm14\n"
"	movaps -160(%rbp), %xmm15\n"
"	leave\n"
"	ret\n"
"\n"
".data\n"
".balign 16\n"
"probe_sentinels:\n"
"	.double 1.25, 2.5\n"
"	.double 3.75, 5.5\n"
"	.double 6.25, 8.5\n"
"	.double 8.75, 11.5\n"
"	.double 11.25, 14.5\n"
"	.double 13.75, 17.5\n"
"	.double 16.25, 20.5\n"
"	.double 18.75, 23.5\n"
"	.double 21.25, 26.5\n"
"	.double 23.75, 29.5\n"
);

int
main(void)
{
	unsigned char out[256];
	double sent_lo[10] = {1.25, 3.75, 6.25, 8.75, 11.25,
	                      13.75, 16.25, 18.75, 21.25, 23.75};
	double sent_hi[10] = {2.5, 5.5, 8.5, 11.5, 14.5,
	                      17.5, 20.5, 23.5, 26.5, 29.5};
	unsigned char expect[160];
	double got_ret, exp_ret;
	int i;

	for (i = 0; i < 10; i++) {
		double pair[2] = {sent_lo[i], sent_hi[i]};
		memcpy(expect + i * 16, pair, 16);
	}
	memset(out, 0, sizeof out);
	probe_call_check((void *)&qbe_xmm, out);

	for (i = 0; i < 10; i++) {
		if (memcmp(out + i * 16, expect + i * 16, 16) != 0) {
			printf("FAIL xmm%d not preserved after QBE call\n", i + 6);
			return 1;
		}
	}

	/* sanity: returned double equals the C mirror of the loop */
	{
		double c[10] = {1.10, 1.20, 1.30, 1.40, 1.50,
		                1.60, 1.70, 1.80, 1.90, 2.00};
		double d[10];
		int it;
		for (it = 0; it < 4; it++) {
			d[0] = c[0] + 0.50;
			d[1] = c[1] + 0.25;
			d[2] = c[2] - 0.125;
			d[3] = c[3] * 1.0009765625;
			d[4] = c[4] / 1.0000001;
			d[5] = c[5] + d[0];
			d[6] = c[6] - d[1];
			d[7] = c[7] * d[2];
			d[8] = c[8] / d[3];
			d[9] = c[9] + d[4];
			memcpy(c, d, sizeof c);
		}
		exp_ret = ((d[0] + d[1]) + (d[2] + d[3]))
		        + ((d[4] + d[5]) + (d[6] + d[7]))
		        + (d[8] + d[9]);
		memcpy(&got_ret, out + 160, 8);
		if (got_ret != exp_ret) {
			printf("FAIL return value got=%.17g exp=%.17g\n", got_ret, exp_ret);
			return 1;
		}
	}
	printf("PASS xmm6-xmm15 preserved and return value ok\n");
	return 0;
}
