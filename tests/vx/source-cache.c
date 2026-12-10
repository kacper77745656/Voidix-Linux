#include "../../vx/src/build.c"
#include <assert.h>
#include <stdio.h>

int main(void)
{
	char dir[] = "/tmp/vx-cache-test-XXXXXX";
	assert(mkdtemp(dir));
	char source[256], dest[256];
	snprintf(source, sizeof source, "%s/source", dir);
	snprintf(dest, sizeof dest, "%s/cache", dir);
	FILE *f = fopen(source, "w");
	assert(f);
	for (int i = 0; i < 10000; i++) assert(fputs("a synthetic source file\n", f) >= 0);
	assert(fclose(f) == 0);
	unsigned char hash[SHA256_LEN], bad[SHA256_LEN] = { 0 }, got[SHA256_LEN];
	assert(sha256_file(source, hash) == 0);
	assert(cache_local_source(source, dest, hash) == 0);
	assert(sha256_file(dest, got) == 0 && !memcmp(got, hash, sizeof hash));
	assert(cache_local_source(source, dest, bad) < 0);
	assert(sha256_file(dest, got) == 0 && !memcmp(got, hash, sizeof hash));
	unlink(source);
	unlink(dest);
	rmdir(dir);
	puts("local source cache verifies content and preserves the previous file");
}
