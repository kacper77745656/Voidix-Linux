#include "../../core/lib/screen.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void)
{
	struct screen screen = { 0 };
	screen.fd = open("/dev/null", O_RDONLY);
	assert(screen.fd >= 0);
	screen.width = 2880;
	screen.height = 1800;
	size_t bytes = (size_t)screen.width * screen.height * 4;
	screen.pix = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	assert(screen.pix != MAP_FAILED);
	void *saved = screen.pix;
	screen.pix[0] = 1;
	screen.pix[(size_t)screen.width * screen.height - 1] = 1;
	screen_close(&screen, 0);
	unsigned char vec;
	errno = 0;
	assert(mincore(saved, 4096, &vec) == -1 && errno == ENOMEM);
	assert(screen.pix == NULL && screen.fd == -1);
	screen_close(&screen, 0);
	puts("screen shadow is unmapped on release");
	return 0;
}
