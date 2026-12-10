#define main vlog_main
#include "../../core/vlog/main.c"
#undef main
#include <assert.h>

int main(void)
{
	char path[] = "/tmp/vlog-test-XXXXXX";
	out = mkstemp(path);
	assert(out >= 0);
	unlink(path);
	char line[101];
	memset(line, 'x', sizeof line);
	line[100] = '\n';
	for (int i = 0; i < 10000; i++) emit(line, sizeof line);
	struct stat st;
	assert(fstat(out, &st) == 0);
	assert(st.st_size <= CAP && st.st_size == size);
	char head[100] = { 0 };
	assert(pread(out, head, sizeof head - 1, 0) > 0);
	assert(strstr(head, "older messages") != NULL);
	close(out);
	puts("vlog trimming keeps the newest messages within the limit");
	return 0;
}
