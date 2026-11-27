/* (2026-11-27) Runs vapp's two packet filters (core/vapp/vapp.c: loopback_filter) on made-up packets in a small BPF
 * interpreter, on any kernel (the laptop's kernel has no BPF until the new boot file). The kernel's own verifier is still the
 * real test; this checks the logic: offsets, constants and jumps. Build and run: sh tests/sandbox/bpf-filter-sim.sh */
#include <stdarg.h>
#include <sys/syscall.h>
long fake_syscall(long n, ...);
#define syscall fake_syscall
#define main vapp_main
#include "../../core/vapp/vapp.c"
#undef main
#undef syscall

static struct bpf_insn got[64];
static int ngot;

long fake_syscall(long n, ...)
{
	va_list ap;
	va_start(ap, n);
	long cmd = va_arg(ap, long);
	union bpf_attr *a = va_arg(ap, union bpf_attr *);
	va_end(ap);
	if (n != SYS_bpf) { errno = ENOSYS; return -1; }
	if (cmd == BPF_PROG_LOAD) {
		ngot = (int)a->insn_cnt;
		memcpy(got, (const void *)(unsigned long)a->insns, sizeof got[0] * (size_t)ngot);
		return 99;
	}
	return 0;
}

/* A packet as the cgroup egress hook sees it: from the IP header on. */
struct pkt { unsigned ifindex, proto; unsigned char data[64]; unsigned len; };

static int run(const struct pkt *p)
{
	unsigned long long r[11] = { 0 };
	unsigned char stack[512];
	memset(stack, 0, sizeof stack);
	r[10] = (unsigned long long)(unsigned long)(stack + sizeof stack);
	struct __sk_buff skb;
	memset(&skb, 0, sizeof skb);
	skb.ifindex = p->ifindex;
	skb.protocol = p->proto;
	r[1] = (unsigned long long)(unsigned long)&skb;
	for (int pc = 0, steps = 0; pc >= 0 && pc < ngot && steps < 1000; pc++, steps++) {
		struct bpf_insn *i = &got[pc];
		unsigned char cls = BPF_CLASS(i->code);
		unsigned long long src = BPF_SRC(i->code) == BPF_X ? r[i->src_reg] : (unsigned long long)(long long)i->imm;
		if (cls == BPF_ALU64) {
			switch (BPF_OP(i->code)) {
			case BPF_MOV: r[i->dst_reg] = src; break;
			case BPF_ADD: r[i->dst_reg] += src; break;
			case BPF_AND: r[i->dst_reg] &= src; break;
			default: printf("unknown alu op\n"); return -1;
			}
		} else if (cls == BPF_LDX) {
			const unsigned char *m = (const unsigned char *)(unsigned long)(r[i->src_reg] + (long long)i->off);
			unsigned long long v = 0;
			int sz = BPF_SIZE(i->code) == BPF_W ? 4 : BPF_SIZE(i->code) == BPF_H ? 2 : 1;
			memcpy(&v, m, (size_t)sz);
			r[i->dst_reg] = v;
		} else if (cls == BPF_JMP) {
			unsigned char op = BPF_OP(i->code);
			if (op == BPF_EXIT) return (int)r[0];
			if (op == BPF_CALL) {                      /* bpf_skb_load_bytes(skb, off, to, len) */
				if (i->imm != BPF_FUNC_skb_load_bytes) { printf("unknown call\n"); return -1; }
				if (r[2] + r[4] > p->len) r[0] = (unsigned long long)-14;
				else { memcpy((void *)(unsigned long)r[3], p->data + r[2], (size_t)r[4]); r[0] = 0; }
				continue;
			}
			int t = op == BPF_JA ? 1 : op == BPF_JEQ ? r[i->dst_reg] == src : op == BPF_JNE ? r[i->dst_reg] != src : -1;
			if (t < 0) { printf("unknown jump\n"); return -1; }
			if (t) pc += i->off;
		} else { printf("unknown class\n"); return -1; }
	}
	printf("ran off the end\n");
	return -1;
}

static struct pkt v4(unsigned ifindex, int a, int b, int c, int d, int proto, int port)
{
	struct pkt p = { .ifindex = ifindex, .proto = 0x0008, .len = 40 };
	p.data[0] = 0x45; p.data[9] = (unsigned char)proto;
	p.data[16] = (unsigned char)a; p.data[17] = (unsigned char)b; p.data[18] = (unsigned char)c; p.data[19] = (unsigned char)d;
	p.data[22] = (unsigned char)(port >> 8); p.data[23] = (unsigned char)port;
	return p;
}

static int npass, nfail;
static void want(const char *what, const struct pkt *p, int expect)
{
	int got_ = run(p);
	if (got_ == expect) { npass++; printf("ok   %s: %s\n", what, got_ ? "passes" : "dropped"); }
	else { nfail++; printf("FAIL %s: got %d, wanted %d\n", what, got_, expect); }
}

int main(void)
{
	const int TCP = 6, UDP = 17, LO = 1, WLAN = 3;
	struct pkt v6 = { .ifindex = LO, .proto = 0xdd86, .len = 60 }, v6w = { .ifindex = WLAN, .proto = 0xdd86, .len = 60 };
	v6.data[24] = v6w.data[24] = 0x20; v6.data[25] = v6w.data[25] = 0x01;   /* 2001:db8::1 */
	v6.data[26] = v6w.data[26] = 0x0d; v6.data[27] = v6w.data[27] = 0xb8;
	if (loopback_filter("/tmp", 0) != 0) { printf("FAIL normal filter not loaded\n"); return 1; }
	printf("-- normal (allowed apps): %d instructions\n", ngot);
	struct pkt p;
	p = v4(WLAN, 93, 184, 215, 14, TCP, 443); want("internet, TCP 443 on wlan", &p, 1);
	p = v4(WLAN, 192, 168, 1, 1, TCP, 80); want("router 192.168.1.1 on wlan", &p, 1);
	p = v4(LO, 127, 0, 0, 1, UDP, 53); want("vdns 127.0.0.1:53 UDP on lo", &p, 1);
	p = v4(LO, 127, 0, 0, 1, TCP, 53); want("vdns 127.0.0.1:53 TCP on lo", &p, 1);
	p = v4(LO, 127, 0, 0, 1, TCP, 8080); want("127.0.0.1:8080 on lo", &p, 0);
	p = v4(LO, 10, 127, 120, 237, TCP, 47011); want("the laptop's own Wi-Fi address on lo", &p, 0);
	p = v4(LO, 10, 127, 120, 237, UDP, 53); want("own Wi-Fi address port 53 on lo", &p, 0);
	p = v4(LO, 127, 0, 0, 1, 1, 0); want("ICMP to 127.0.0.1 on lo", &p, 0);
	p = v4(LO, 127, 0, 0, 1, UDP, 53); p.data[0] = 0x46; want("IP options on lo", &p, 0);
	p = v4(LO, 127, 0, 0, 1, UDP, 53); p.len = 10; want("short packet on lo", &p, 0);
	want("IPv6 on lo", &v6, 0);
	want("IPv6 on wlan", &v6w, 1);
	if (loopback_filter("/tmp", 1) != 0) { printf("FAIL local filter not loaded\n"); return 1; }
	printf("-- local only: %d instructions\n", ngot);
	p = v4(WLAN, 93, 184, 215, 14, TCP, 443); want("internet, TCP 443", &p, 0);
	p = v4(WLAN, 8, 8, 8, 8, UDP, 53); want("public DNS 8.8.8.8", &p, 0);
	p = v4(WLAN, 192, 168, 1, 50, TCP, 631); want("printer 192.168.1.50", &p, 1);
	p = v4(WLAN, 192, 169, 1, 50, TCP, 80); want("192.169.1.50 (not private)", &p, 0);
	p = v4(WLAN, 10, 1, 2, 3, UDP, 5353); want("10.1.2.3", &p, 1);
	p = v4(WLAN, 11, 1, 2, 3, TCP, 80); want("11.1.2.3 (not private)", &p, 0);
	p = v4(WLAN, 172, 16, 0, 1, TCP, 80); want("172.16.0.1", &p, 1);
	p = v4(WLAN, 172, 31, 255, 254, TCP, 80); want("172.31.255.254", &p, 1);
	p = v4(WLAN, 172, 32, 0, 1, TCP, 80); want("172.32.0.1 (not private)", &p, 0);
	p = v4(WLAN, 172, 15, 0, 1, TCP, 80); want("172.15.0.1 (not private)", &p, 0);
	p = v4(WLAN, 169, 254, 1, 1, TCP, 80); want("169.254.1.1", &p, 1);
	p = v4(LO, 127, 0, 0, 1, UDP, 53); want("vdns on lo (no lookups)", &p, 0);
	p = v4(LO, 10, 127, 120, 237, TCP, 80); want("own Wi-Fi address on lo", &p, 0);
	want("IPv6 to the internet (2001:db8::1)", &v6w, 0);
	p = v6w; p.data[24] = 0xfd; p.data[25] = 0x12; want("IPv6 fd12:: (unique local)", &p, 1);
	p = v6w; p.data[24] = 0xfc; want("IPv6 fc00::", &p, 1);
	p = v6w; p.data[24] = 0xfe; p.data[25] = 0x80; want("IPv6 fe80:: (link-local)", &p, 1);
	p = v6w; p.data[24] = 0xfe; p.data[25] = 0xc0; want("IPv6 fec0:: (not link-local)", &p, 0);
	p = v6w; p.data[24] = 0xfb; want("IPv6 fb00:: (not private)", &p, 0);
	p = v6; p.data[24] = 0xfd; want("IPv6 fd.. on lo", &p, 0);
	printf("%d passed, %d failed\n", npass, nfail);
	return nfail != 0;
}
