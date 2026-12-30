/* The library in V-Media: its groups, favourites and the sounds used last. */
#include "studio_patches.h"
static char bank_prefs[4096],query[64];
static int swap_pad=-1;
static int recent, patch_page, add_kind, filter;
static const char *groups[]={"All","Lofi","Keys","Guitars","Synths","Pads","Leads","Bass","Drums","GM","Favourites","Recent"};
#ifdef VMEDIA_SYSTEM
static char print_path[4096];
#endif

static void open_bank(const char *home)
{
#ifdef VMEDIA_SYSTEM
	if (!system_file(print_path,sizeof print_path,"lib/vmedia/vmedia-print") || access(print_path,X_OK)) print_path[0]=0;
#endif
	read_bank(home);
	if (!patch_count) return;
	snprintf(bank_prefs,sizeof bank_prefs,"%s/.vmedia-sounds",home);
	FILE *f=fopen(bank_prefs,"r");
	if (!f) return;
	int id,star,time;
	while (fscanf(f,"%9d %1d %9d",&id,&star,&time)==3) {
		struct patch *p=lookup(id);
		if (!p) continue;
		p->favourite=star; p->recent=time;
		if (time>recent) recent=time;
	}
	fclose(f);
}

static void save_bank_prefs(void)
{
	int fd=open(bank_prefs,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);
	if (fd<0) return;
	for (int i=0;i<patch_count;i++) {
		struct patch *p=patches+i;
		if (p->favourite || p->recent) dprintf(fd,"%d %d %d\n",p->id,p->favourite,p->recent);
	}
	close(fd);
}
