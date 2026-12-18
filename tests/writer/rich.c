#include "wdocx.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
	struct wdoc *d = wd_new(), *other = wd_new();
	char err[128];
	size_t n, m, c = 0, a = 0;
	assert(d && other);
	assert(wd_break(d,0)==0);
	assert(wd_delete(d,0,1)==1 && !d->para[0].page);
	assert(wd_insert(d,0,"Title\n",6,&WD_DEFAULT_STYLE,0)==6);
	char *legacy = wd_save(d,WF_VXD,&n);
	assert(legacy && !memcmp(legacy,"VXD1\n",5));
	assert(!wd_load(other,legacy,n,WF_VXD,err,sizeof err));
	free(legacy);
	assert(wd_table(d,6,2,2)==6);
	assert(wd_insert(d,6,"One",3,&WD_DEFAULT_STYLE,0)==3);
	assert(wd_insert(d,d->para[2].start,"Two",3,&WD_DEFAULT_STYLE,0)==3);
	assert(wd_table(d,d->para[3].start,1,2)>0);
	assert(d->para[6].cell==1 && d->para[6].cols==2);
	wd_delete(d,d->para[3].start,d->para[5].start);
	assert(d->para[4].cell==1 && !d->para[5].cols);
	assert(!wd_break(d,d->len-1));
	unsigned char png[4096];
	FILE *f = fopen("test.png","rb");
	assert(f);
	size_t len = fread(png,1,sizeof png,f);
	fclose(f);
	wd_checkpoint(d,d->len-1,d->len-1,0);
	assert(!wd_picture(d,d->len-1,png,len,160,90));
	assert(wd_undo(d,&c,&a) && d->len==c+1);
	assert(wd_redo(d,&c,&a) && d->sty[d->len-4].image==1);
	char *vxd = wd_save(d,WF_VXD,&n);
	assert(vxd && !memcmp(vxd,"VXD2\n",5));
	assert(!wd_load(other,vxd,n,WF_VXD,err,sizeof err));
	assert(other->para[6].page && other->para[2].cell==1);
	assert(other->images[0].len==len && !memcmp(other->images[0].data,png,len));
	char *again = wd_save(other,WF_VXD,&m);
	assert(again && m==n && !memcmp(vxd,again,n));
	free(again);
	char *txt = wd_save(other,WF_TXT,&m);
	assert(txt && strstr(txt,"One\tTwo") && strstr(txt,"[Image]"));
	free(txt);
	const char *bad[] = {
		"VXD2\np 0 115 0 0 0 12 0\nlayout 2 0 0\n",
		"VXD2\np 0 115 0 0 0 12 0\npicture 1\n",
		"VXD2\nimage 65 1 1 9\nxxxxxxxxx\n"
	};
	for (size_t i=0; i<sizeof bad/sizeof *bad; i++)
		assert(wd_load(other,bad[i],strlen(bad[i]),WF_VXD,err,sizeof err));
	assert(wd_load(other,vxd,40,WF_VXD,err,sizeof err));
	assert(other->para[6].page && !memcmp(other->buf,d->buf,d->len));
	free(vxd);
	uint32_t pal[WD_NCOLOURS] = {0};
	int head[] = {24,20,16};
	unsigned char *doc = wd_docx(other,pal,head,&m);
	f = fopen("test.docx","wb");
	assert(doc && f && fwrite(doc,1,m,f)==m && !fclose(f));
	free(doc);
	wd_free(d);
	wd_free(other);
	return 0;
}
