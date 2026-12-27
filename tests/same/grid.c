/* fuzz ROUNDS SEED: random output, sizes and scrolling through the old and the new terminal grid; all that shows must be the same */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#define D(s) void *s##_new(int,int,int); void s##_free(void *); void s##_write(void *,const char *,size_t); int s##_size(void *,int,int); void s##_view(void *,int); void s##_clean(void *); size_t s##_dump(void *,unsigned char *); void s##_replied(void *);
D(o) D(n)
/* every allocation ends at a page nobody may touch, and a freed one is taken away */
static long pages; static struct { void *p; char *m; size_t n; } held[20000]; static int fail,failed;
static unsigned rnd(unsigned n);
void *g_malloc(size_t n) { if (fail && !rnd(12)) { failed++; return NULL; } size_t a=(n+4095)/4096*4096; char *m=mmap(0,a+4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); if (m==MAP_FAILED || pages==20000) return NULL; mprotect(m+a,4096,PROT_NONE); memset(m,0xA5,a); void *p=m+a-(n+7)/8*8; held[pages].p=p; held[pages].m=m; held[pages++].n=a+4096; return p; }
void *g_calloc(size_t a,size_t b) { void *p=g_malloc(a*b); if (p) memset(p,0,a*b); return p; }
void g_free(void *p) { if (!p) return; for (long i=pages-1;i>=0;i--) if (held[i].p==p) { munmap(held[i].m,held[i].n); held[i]=held[--pages]; return; } abort(); }
static uint64_t z; static unsigned rnd(unsigned n) { z^=z<<13; z^=z>>7; z^=z<<17; return (z>>11)%n; }
static char b[70000]; static size_t len; static void add(const char *f,int x,int y) { len+=sprintf(b+len,f,x,y); }
static void letters(int n) { while (n--) b[len++]=rnd(9)?33+rnd(94):' '; }
static void piece(void)
{
	static const char fin[]="@ABCDEFGHIJKLMPSTXZ`abcdefghlmnrsu"; static const int modes[]={1,6,7,25,47,1047,1048,1049,2004,4,12};
	switch (rnd(22)) {
	case 0: case 1: case 2: case 3: letters(rnd(60)); break;
	case 4: letters(rnd(400)); break;
	case 5: case 6: for (int i=rnd(6);i>=0;i--) { letters(rnd(30)); if (rnd(8)) b[len++]='\r'; b[len++]='\n'; } break;
	case 7: add("\033[%d;%dH",rnd(60),rnd(140)); break;
	case 8: if (rnd(2)) add("\033[%dm",rnd(110),0); else add("\033[%d;5;%dm",rnd(2)?38:48,rnd(256)); break;
	case 9: add("\033[38;2;%d;%d;7m",rnd(256),rnd(256)); break;
	case 10: case 11: case 12: add("\033[%d",rnd(rnd(3)?8:200),0); if (rnd(2)) add(";%d",rnd(80),0); b[len++]=fin[rnd(sizeof fin-1)]; break;
	case 13: add("\033[?%d%c",modes[rnd(11)],rnd(2)?'h':'l'); break;
	case 14: add("\033[4%c",rnd(3)?'l':'h',0); break;
	case 15: add("\033[%d;%dr",rnd(20),rnd(60)); break;
	case 16: { static const char *u[]={"\xc3\xa9","\xe2\x94\x80","\xe2\x95\x90","\xf0\x9f\x98\x80","\xcc\x81","\xe2\x80\x8b","\xff","\xc3","\xe2\x94"}; for (int i=rnd(9);i>=0;i--) len+=sprintf(b+len,"%s",u[rnd(9)]); break; }
	case 17: { static const char *u[]={"\033(0","\033(B","\033)0","\016","\017","\033D","\033E","\033M","\0337","\0338","\033H","\033=","\033>","\t","\b","\033#8","\030","\033]0;title\007","\033Pxx\033\\","\033[!p","\033[>c","\033[c"}; for (int i=rnd(3);i>=0;i--) len+=sprintf(b+len,"%s",u[rnd(22)]); break; }
	case 18: for (int i=rnd(5);i>=0;i--) b[len++]=rnd(256); break;
	case 19: if (!rnd(12)) add("\033c",0,0); else if (!rnd(6)) add("\033[3J",0,0); break;
	case 20: add("\033[%d%c",1+rnd(5),rnd(2)?'S':'T'); break;
	case 21: letters(rnd(200)); add("\033[%db",rnd(300),0); break;
	}
}
int main(int c,char **v)
{
	int rounds=atoi(v[1]),want=getenv("FAIL")!=NULL; (void)c; z=strtoull(v[2],0,10)*0x9E3779B97F4A7C15ull+1; static unsigned char A[4000000],B[4000000]; long bytes=0,seen=0;
	for (int r=0;r<rounds;r++) {
		int cols=1+rnd(150),rows=1+rnd(55),sb=rnd(4)?1+rnd(60):0; void *o=o_new(cols,rows,sb),*n=n_new(cols,rows,sb); if (!o || !n) return 2; fail=want;
		for (int k=0;k<60;k++) {
			len=0; for (int i=1+rnd(12);i>0;i--) piece();
			if (!rnd(9)) { cols=1+rnd(150); rows=1+rnd(55); int x=o_size(o,cols,rows),y=n_size(n,cols,rows); if (y && fail) { fail=0; y=n_size(n,cols,rows); fail=1; } if (x!=y) { puts("resize"); return 1; } }
			if (!rnd(5)) { int by=(int)rnd(40)-15; o_view(o,by); n_view(n,by); }
			if (rnd(2)) { o_clean(o); n_clean(n); }
			/* each gets the same bytes in portions of its own */
			for (int side=0;side<2;side++) { int whole=rnd(3); for (size_t i=0;i<len;) { size_t m=whole?len:1+rnd(rnd(2)?3:50); if (m>len-i) m=len-i; (side?n_write:o_write)(side?n:o,b+i,m); i+=m; } }
			bytes+=len;
			size_t a=o_dump(o,A),d=n_dump(n,B); seen++; if (want) { o_replied(o); n_replied(n); continue; }
			if (a!=d || memcmp(A,B,a)) { size_t i=0; while (i<a && i<d && A[i]==B[i]) i++; printf("seed %s round %d step %d: %dx%d differ at byte %zu of %zu/%zu (%d %d)\n",v[2],r,k,cols,rows,i,a,d,A[i],B[i]); return 1; }
			o_replied(o); n_replied(n);
		}
		fail=0; o_free(o); n_free(n);
	}
	printf("seed %s: %d screens, %ld pictures, %ld bytes the same; %ld allocations left, %d refused\n",v[2],rounds,seen,bytes,pages,failed); return 0;
}
