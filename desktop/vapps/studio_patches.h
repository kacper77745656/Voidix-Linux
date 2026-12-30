/* The library's sounds, which songs name by their numbers: read-only, locally rendered multisamples in a package of their own.
   For V-Media, and for V-Music, which plays V-Media's songs. Each mapping stays valid for playback, undo and preview until the
   last worker has joined. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
enum { PATCH_LIMIT=768 };
struct patch {
	int id, favourite, recent;
	char category[24], name[96];
	const int16_t *pcm;
};
static struct patch patches[PATCH_LIMIT];
static int patch_count;
static char bank_path[4096];

static struct patch *lookup(int id)
{
	if (id) for (int i=0;i<patch_count;i++) if (patches[i].id==id) return patches+i;
	return NULL;
}

static int percussion(struct patch *p) { return !strcmp(p->category,"Drums"); }

#ifdef VMEDIA_SYSTEM
/* Locate the read-only add-on under the same prefix as the running app. It stays a system package when Apps has the app itself in
   /var/apps, so it is in /usr then. */
static int system_file(char *path,size_t size,const char *name)
{
	char exe[4096];
	ssize_t len=readlink("/proc/self/exe",exe,sizeof exe-64);
	if (len<=0 || len>=(ssize_t)sizeof exe-64) return 0;
	exe[len]=0;
	char *base=strrchr(exe,'/');
	if (!base) return 0;
	if (!strncmp(exe,"/var/apps/",10)) base=stpcpy(exe,"/usr/bin");
	*base=0;
	return snprintf(path,size,"%s/../%s",exe,name)<(int)size;
}
#endif

/* The list of the sounds. The sounds themselves are mapped when a song needs them. */
static void read_bank(const char *home)
{
	const char *custom=getenv("VMEDIA_LIBRARY");
	if (custom) snprintf(bank_path,sizeof bank_path,"%s",custom);
#ifdef VMEDIA_SYSTEM
	else if (system_file(bank_path,sizeof bank_path,"share/vmedia-sounds")) ;
#endif
	else snprintf(bank_path,sizeof bank_path,"%s/vwork/vmedia-sounds",home);
	char path[4200];
	snprintf(path,sizeof path,"%s/index",bank_path);
	FILE *f=fopen(path,"r");
	if (!f) return;
	char line[240];
	while (patch_count<PATCH_LIMIT && fgets(line,sizeof line,f)) {
		struct patch *p=patches+patch_count;
		if (sscanf(line,"%9d\t%23[^\t]\t%95[^\n]",&p->id,p->category,p->name)==3 &&
		    p->id>0 && p->id<=0xfffffff && !lookup(p->id)) patch_count++;
	}
	fclose(f);
}

static int map_patch(struct patch *p)
{
	if (!p) return 0;
	if (p->pcm) return 1;
	char path[4200];
	snprintf(path,sizeof path,"%s/%07x.pcm",bank_path,p->id);
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if (fd<0) return 0;
	struct stat st;
	int size=(percussion(p)?6:16)*96000*2;
	if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size==size) {
		void *mem=mmap(NULL,size,PROT_READ,MAP_PRIVATE,fd,0);
		if (mem!=MAP_FAILED) p->pcm=mem;
	}
	close(fd);
	return p->pcm!=NULL;
}

static int resolve_patches(struct song *song)
{
	int ok=1;
	for (int i=0;i<song->tracks;i++) {
		struct sequence *q=song->sequence+i;
		for (int k=0;k<PADS;k++) if (q->lane_patch[k]) {
			struct patch *p=lookup(q->lane_patch[k]);
			if (map_patch(p) && percussion(p)) q->lane_pcm[k]=p->pcm;
			else ok=0;
		}
		if (!q->patch) continue;
		struct patch *p=lookup(q->patch);
		if (map_patch(p) && percussion(p)==(q->instrument==BEAT_TRACK)) q->samples=p->pcm;
		else ok=0;
	}
	return ok;
}
