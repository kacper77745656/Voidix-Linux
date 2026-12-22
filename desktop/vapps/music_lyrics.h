struct lyric { int64_t at; char *text; };
static struct lyric lines[4096];
static int line_count;

static int lyric_order(const void *a,const void *b)
{
	const struct lyric *x=a,*y=b;
	return (x->at>y->at)-(x->at<y->at);
}

static void load_lyrics(void)
{
	while (line_count) free(lines[--line_count].text);
	if (current<0) return;
	char path[PATH_MAX+8],buf[2048];
	strcpy(path,lib.songs[current].path);
	char *ext=strrchr(path,'.');
	if (!ext) return;
	strcpy(ext,".lrc");
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if (fd<0) return;
	struct stat st;
	if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size>2*1024*1024) { close(fd); return; }
	FILE *f=fdopen(fd,"r");
	if (!f) { close(fd); return; }
	while (fgets(buf,sizeof buf,f) && line_count<4096) {
		buf[strcspn(buf,"\r\n")]=0;
		char *p=buf;
		int first=line_count,minutes,n=0;
		double seconds;
		while (line_count<4096) {
			n=0;
			if (sscanf(p,"[%5d:%lf]%n",&minutes,&seconds,&n)!=2 || !n) break;
			if (minutes<0 || !isfinite(seconds) || seconds<0 || seconds>=60) break;
			lines[line_count++].at=llround((minutes*60+seconds)*1e6);
			p+=n;
		}
		for (int i=first;i<line_count;i++) lines[i].text=strdup(p);
	}
	fclose(f);
	qsort(lines,line_count,sizeof *lines,lyric_order);
}

/* How many lines have begun. */
static int lyric_now(void)
{
	int i=0;
	while (i<line_count && lines[i].at<=position) i++;
	return i;
}

static void lyrics(int width,int bottom)
{
	int i=lyric_now();
	if (i && lines[i-1].text) text(12,bottom-44,width-24,38,lines[i-1].text,16,C_LIGHT,1);
}
