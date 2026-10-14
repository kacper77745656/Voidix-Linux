/* Which Lunar Lake instruction groups can this CPU (or emulator) run?
 * Each group runs one instruction; SIGILL means "not supported". */
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

static sigjmp_buf jb;
static void on_sigill(int s) { (void)s; siglongjmp(jb, 1); }

#define T(name, code) do { \
	if (sigsetjmp(jb, 1) == 0) { __asm__ volatile(code ::: "memory"); \
		printf("  ok    %s\n", name); ok++; } \
	else { printf("  FAIL  %s\n", name); fail++; } } while (0)

int main(void)
{
	static unsigned char mem[64] __attribute__((aligned(64)));
	int ok = 0, fail = 0;
	struct sigaction sa; memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_sigill; sigaction(SIGILL, &sa, 0);
	(void)mem;

	T("AVX2 (x86-64-v3 baseline)", "vpaddd %%ymm1, %%ymm2, %%ymm3");
	T("FMA", "vfmadd231ps %%ymm1, %%ymm2, %%ymm3");
	T("BMI2", "pdep %%rax, %%rbx, %%rcx");
	T("MOVBE", "movbe (%%rsp), %%rax");
	T("AES-NI", "aesenc %%xmm1, %%xmm2");
	T("PCLMULQDQ", "pclmulqdq $0, %%xmm1, %%xmm2");
	T("VAES (256-bit)", "vaesenc %%ymm1, %%ymm2, %%ymm3");
	T("VPCLMULQDQ (256-bit)", "vpclmulqdq $0, %%ymm1, %%ymm2, %%ymm3");
	T("GFNI", "gf2p8mulb %%xmm1, %%xmm2");
	T("SHA-NI", "sha256rnds2 %%xmm1, %%xmm2");
	T("AVX-VNNI", "%{vex%} vpdpbusd %%ymm1, %%ymm2, %%ymm3");
	T("AVX-IFMA", "%{vex%} vpmadd52luq %%ymm1, %%ymm2, %%ymm3");
	T("AVX-VNNI-INT8", "vpdpbssd %%ymm1, %%ymm2, %%ymm3");
	T("AVX-VNNI-INT16", "vpdpwsud %%ymm1, %%ymm2, %%ymm3");
	T("AVX-NE-CONVERT", "vcvtneps2bf16 %%ymm1, %%xmm2");
	T("SHA512", "vsha512msg1 %%xmm1, %%ymm2");
	T("SM3", "vsm3msg1 %%xmm1, %%xmm2, %%xmm3");
	T("SM4", "vsm4key4 %%ymm1, %%ymm2, %%ymm3");
	T("CMPCCXADD", "xor %%eax, %%eax; xor %%ecx, %%ecx; cmpexadd %%ecx, %%eax, -8(%%rsp)");
	T("ADX", "adcx %%rax, %%rbx");
	T("RDPID", "rdpid %%rax");
	T("CLWB", "clwb (%%rsp)");
	T("MOVDIRI", "movdiri %%eax, (%%rsp)");
	T("SERIALIZE", "serialize");

	printf("%d ok, %d not supported\n", ok, fail);
	return fail != 0;
}
