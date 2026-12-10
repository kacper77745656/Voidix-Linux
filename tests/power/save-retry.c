#define main vpower_main
#include "../../core/power/vpower.c"
#undef main
#include <assert.h>

int main(void)
{
	char dir[] = "/tmp/vpower-save-XXXXXX";
	assert(mkdtemp(dir));
	snprintf(p_state, sizeof p_state, "%s/state", dir);
	char blocked[300];
	snprintf(blocked, sizeof blocked, "%s.new", p_state);
	assert(mkdir(blocked, 0700) == 0);
	volume = 37;
	save_at = now_ms() - 1;
	save_state();
	assert(save_at > now_ms() + 25000);
	assert(rmdir(blocked) == 0);
	volume = 42;
	save_state();
	assert(save_at == 0);
	FILE *f = fopen(p_state, "r");
	assert(f);
	char line[80];
	assert(fgets(line, sizeof line, f));
	assert(!strcmp(line, "volume 42\n"));
	fclose(f);
	unlink(p_state);
	rmdir(dir);
	puts("failed save backs off and a later retry saves the latest state");
}
