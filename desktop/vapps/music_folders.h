#include <sys/inotify.h>

static char folder[PATH_MAX];
static int watcher=-1, watch_count;
static struct watched {
	int wd;
	char *path;
} watches[1024];

static void browse_path(const char *path)
{
	for (int i=0;i<file_count;i++) free(files[i]);
	free(files);
	files=NULL;
	snprintf(folder,sizeof folder,"%s",path);
	file_count=scandir(folder,&files,supported,alphasort);
	show(IMPORT);
	if (file_count<0) say("Could not open folder.");
}

static void show_folder(const char *path)
{
	char dir[PATH_MAX];
	snprintf(dir,sizeof dir,"%s",path);
	char *end=strrchr(dir,'/');
	if (!end) { say("Folder unavailable"); return; }
	*end=0;
	browse_path(dir);
}

static void browse(void) { browse_path(lib.downloads); }

/* A song in a watched folder. The ones that were taken out of the library stay out; only the user adds those again.
   One that only its own app may read waits until it is dragged in: Files shares it then. */
static int found(const char *path)
{
	return access(path,R_OK) || (library_find(&lib,path)<0 && library_removed(&lib,path)) || import_path(path,0);
}

static int scan_folder(const char *path,int watch,int depth)
{
	if (depth>48) return 0;
	int fd=open(path,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC);
	if (fd<0) return 0;
	DIR *dir=fdopendir(fd);
	if (!dir) { close(fd); return 0; }
	int ok=1;
	if (watch) {
		int wd=inotify_add_watch(watcher,path,IN_CLOSE_WRITE|IN_MOVED_TO|IN_CREATE|IN_ONLYDIR|IN_DONT_FOLLOW);
		int i=0;
		while (i<watch_count && watches[i].wd!=wd) i++;
		if (wd<0 || i==1024) ok=0;
		else if (i==watch_count) {
			char *copy=strdup(path);
			if (copy) watches[watch_count++]=(struct watched){wd,copy};
			else ok=0;
		}
	}
	struct dirent *entry;
	while ((entry=readdir(dir))) {
		if (entry->d_name[0]=='.') continue;
		char child[PATH_MAX];
		if (snprintf(child,sizeof child,"%s/%s",path,entry->d_name)>=PATH_MAX) { ok=0; continue; }
		struct stat st;
		if (fstatat(fd,entry->d_name,&st,AT_SYMLINK_NOFOLLOW)) continue;
		if (S_ISDIR(st.st_mode)) ok&=scan_folder(child,watch,depth+1);
		else if (S_ISREG(st.st_mode) && music_file(child)) ok&=watch?found(child):import_path(child,0);
	}
	closedir(dir);
	return ok;
}

static void folder_event(struct vwin *w,int fd,void *data)
{
	(void)w; (void)data;
	_Alignas(struct inotify_event) char buf[16384];
	ssize_t n=read(fd,buf,sizeof buf);
	int before=lib.count;
	for (ssize_t at=0;at<n;) {
		struct inotify_event *e=(void *)(buf+at);
		at+=sizeof *e+e->len;
		if (e->mask&IN_Q_OVERFLOW) say("Folder events lost. Import the folder again.");
		for (int i=0;i<watch_count;i++) if (watches[i].wd==e->wd) {
			if (e->mask&IN_IGNORED) {
				free(watches[i].path); watches[i]=watches[--watch_count]; break;
			}
			if (!e->len || e->name[0]=='.') break;
			char path[PATH_MAX];
			if (snprintf(path,sizeof path,"%s/%s",watches[i].path,e->name)>=PATH_MAX) break;
			int list=playlist,album=own;
			playlist=own=-1;
			if (e->mask&IN_ISDIR) scan_folder(path,1,0);
			else if ((e->mask&(IN_CLOSE_WRITE|IN_MOVED_TO)) && music_file(path)) found(path);
			playlist=list; own=album;
			break;
		}
	}
	if (before!=lib.count) save();
}

static void watch_folders(void)
{
	if (watcher>=0) {
		vwin_unwatch_fd(ui.win,watcher);
		close(watcher);
	}
	while (watch_count) free(watches[--watch_count].path);
	watcher=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
	if (watcher<0 || vwin_watch_fd(ui.win,watcher,folder_event,NULL)) { say("Folder watching unavailable."); return; }
	int list=playlist,album=own,before=lib.count;
	playlist=own=-1;
	for (int i=0;i<lib.folders;i++) if (!scan_folder(lib.roots[i],1,0)) say("Some folders could not be watched.");
	playlist=list; own=album;
	if (before!=lib.count) save();
}

static void import_folder(int watch)
{
	if (watch) {
		if (strpbrk(folder,"\r\n\t")) { say("Invalid folder name"); return; }
		int i=0;
		while (i<lib.folders && strcmp(lib.roots[i],folder)) i++;
		if (i==32) { say("Folder limit reached"); return; }
		if (i==lib.folders) strcpy(lib.roots[lib.folders++],folder);
		view(-1);
		scan_folder(folder,0,0); /* asked for: with the songs that were taken out */
		watch_folders();
	} else {
		int ok=scan_folder(folder,0,0);
		view_again();
		if (!ok) say("Some files could not be imported.");
	}
	save();
}
