#define main vpower_main
#include "../../core/power/vpower.c"
#undef main
#include <assert.h>
#include <sys/prctl.h>
#include <sys/wait.h>

static void put(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

int main(void)
{
	char dir[] = "/tmp/vpower-audio-XXXXXX";
	assert(mkdtemp(dir));
	set_paths(dir);
	char path[1024];
	snprintf(path, sizeof path, "%s/run", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/run/vaudio", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/run/vinit", dir); assert(mkdir(path, 0700) == 0);
	pid_t child = fork();
	assert(child >= 0);
	if (!child) { prctl(PR_SET_NAME, "vaudio"); pause(); _exit(0); }
	char text[128];
	snprintf(text, sizeof text, "vaudio running %d 0\n", (int)child);
	put(p_init_status, text);
	put(p_audio_playing, "-\n");
	for (int i = 0; i < 100 && !mixer_running(); i++) usleep(1000);
	assert(audio_playing());
	put(p_audio_playing, "");
	assert(!audio_playing());
	put(p_audio_playing, "-\n");
	kill(child, SIGTERM); waitpid(child, NULL, 0);
	assert(!audio_playing());

	snprintf(path, sizeof path, "%s/asound", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/asound/card0", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/asound/card0/pcm31p", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/asound/card0/pcm31p/sub0", dir); assert(mkdir(path, 0700) == 0);
	snprintf(path, sizeof path, "%s/asound/card0/pcm31p/sub0/status", dir); put(path, "state: RUNNING\n");
	assert(audio_playing());
	put(path, "state: PREPARED\n");
	assert(!audio_playing());
	unlink(path);
	snprintf(path, sizeof path, "%s/asound/card0/pcm31p/sub0", dir); rmdir(path);
	snprintf(path, sizeof path, "%s/asound/card0/pcm31p", dir); rmdir(path);
	snprintf(path, sizeof path, "%s/asound/card0", dir); rmdir(path);
	snprintf(path, sizeof path, "%s/asound", dir); rmdir(path);
	unlink(p_audio_playing);
	unlink(p_init_status);
	snprintf(path, sizeof path, "%s/run/vaudio", dir); rmdir(path);
	snprintf(path, sizeof path, "%s/run/vinit", dir); rmdir(path);
	snprintf(path, sizeof path, "%s/run", dir); rmdir(path);
	rmdir(dir);
	puts("playback detection handles active, stopped, stale and high-numbered devices");
	return 0;
}
