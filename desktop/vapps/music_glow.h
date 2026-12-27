/* Now Playing's background: the cover's colours as eight by eight very soft patches, darker further down. Only the patches
 * are kept. Each pixel is worked out from its place, so any part can be drawn again and is the same as in a whole picture
 * (a kept picture would take 18 MB at 2880x1800). */
static struct glow {
	int w,h;                    /* the area in pixels (w 0: no cover, plain C_BG) */
	uint32_t ground;
	int16_t patch[8][8][4];     /* blue, green, red, opaque; 128ths */
} glow;

/* Called for each whole picture. Bright covers are toned down: text stays readable on them. */
static void glow_set(int w,int h)
{
	int side=SCL(64);
	struct vk_image *im=artwork(current,side);        /* (the size the player shows: read once for both) */
	glow.w=im && w>0 && h>0?w:0; glow.h=h; glow.ground=C_BG;
	if (!glow.w) { memset(glow.patch,0,sizeof glow.patch); return; }
	for (int j=0;j<8;j++) for (int i=0;i<8;i++) {
		int x0=i*im->w/8,x1=(i+1)*im->w/8,y0=j*im->h/8,y1=(j+1)*im->h/8,n=(x1-x0)*(y1-y0);
		float sum[3]={0};
		for (int y=y0;y<y1;y++) for (int x=x0;x<x1;x++)
			for (int k=0;k<3;k++) sum[k]+=im->pix[(size_t)y*im->w+x]>>8*k&255;
		float light=(.11f*sum[0]+.59f*sum[1]+.3f*sum[2])/n,tone=light>120?120/light:1;
		for (int k=0;k<3;k++) glow.patch[j][i][k]=n?sum[k]/n*tone*128:0;
	}
	/* Each patch takes on some of its neighbours: a shape in the cover does not show as a square. */
	for (int across=0;across<2;across++) for (int j=0;j<8;j++) for (int k=0;k<3;k++) {
		int16_t *p[10];
		int was[10];
		for (int i=0;i<10;i++) {
			int at=i<1?0:i>8?7:i-1;
			p[i]=across?&glow.patch[at][j][k]:&glow.patch[j][at][k];
			was[i]=*p[i];
		}
		for (int i=1;i<9;i++) *p[i]=(was[i-1]+2*was[i]+was[i+1])/4;
	}
}

/* The box x0,y0..x1,y1 of the window drawn into `cv`, whose corner is at ox,oy of the window. */
static void glow_box(struct vk_canvas *cv,int ox,int oy,int x0,int y0,int x1,int y1)
{
	static int16_t ramp[8192],order[8][12][4];       /* how far each pixel is into its patch; an 8x8 dither against steps */
	static int ready;
	if (x0<ox) x0=ox;
	if (x1>ox+cv->w) x1=ox+cv->w;
	if (y0<oy+vk_top(cv)) y0=oy+vk_top(cv);
	if (y1>oy+vk_bottom(cv)) y1=oy+vk_bottom(cv);
	if (cv->page) {                                  /* only the parts of the window that are to be drawn (vkit/vk_page.h) */
		struct vk_clip b={x0-ox,y0-oy,x1-ox,y1-oy},k;
		if (vk_note(cv,vk_number(0x6c6f77,&glow,sizeof glow),b,(struct vk_clip){0},0)) return;
		struct vk_canvas all=*cv;
		all.page=NULL;
		for (int i=0;vk_next(cv,&i,b,&k);) glow_box(&all,ox,oy,ox+k.x0,oy+k.y0,ox+k.x1,oy+k.y1);
		return;
	}
	if (!glow.w || glow.w>8184) {
		for (int y=y0;y<y1;y++) for (int x=x0;x<x1;x++) vk_row(cv,y-oy)[x-ox]=glow.ground;
		return;
	}
	int edge[8];                                     /* the patches meet at whole groups of four pixels */
	for (int i=0;i<8;i++) edge[i]=(i*glow.w/7+3)/4*4;
	if (ready!=glow.w) {
		for (int i=0;i<7;i++) for (int x=edge[i];x<edge[i+1];x++) {
			float t=(x+.5f-edge[i])/(edge[i+1]-edge[i]);
			ramp[x]=t*t*(3-2*t)*32767;
		}
		for (int y=0;y<8;y++) for (int x=0;x<12;x++) {
			int a=x^y,v=(a&1)<<5|(y&1)<<4|(a&2)<<2|(y&2)<<1|(a&4)>>1|(y&4)>>2;
			for (int k=0;k<4;k++) order[y][x][k]=2*v;
		}
		ready=glow.w;
	}
	for (int y=y0;y<y1;y++) {
		float at=(y+.5f)/glow.h,v=fminf(at,1)*7;
		int j=v;
		if (j>6) j=6;
		float f=v-j,fade=.34f*(1-.55f*fminf(at,1));
		f=f*f*(3-2*f);
		int16_t row[8][4];
		for (int i=0;i<8;i++) for (int k=0;k<4;k++)
			row[i][k]=k==3?255*128:(glow.patch[j][i][k]*(1-f)+glow.patch[j+1][i][k]*f)*fade+(glow.ground>>8*k&255)*128*(1-fade);
		uint32_t *line=vk_row(cv,y-oy)-ox;
		int x=x0&~3,i=0;
		while (i<6 && edge[i+1]<=x) i++;
		for (;x<x1;i++) {
			__m128i base=_mm_loadl_epi64((const __m128i *)row[i]),step=_mm_loadl_epi64((const __m128i *)row[i+1]);
			base=_mm_unpacklo_epi64(base,base);
			step=_mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi64(step,step),base),1);
			for (int end=i<6 && edge[i+1]<x1?edge[i+1]:x1;x<end;x+=4) {
				__m128i t=_mm_loadl_epi64((const __m128i *)(ramp+x));
				t=_mm_unpacklo_epi16(t,t);
				const __m128i *noise=(const __m128i *)order[y&7][x&7];
				__m128i a=_mm_add_epi16(base,_mm_mulhi_epi16(step,_mm_unpacklo_epi32(t,t)));
				__m128i b=_mm_add_epi16(base,_mm_mulhi_epi16(step,_mm_unpackhi_epi32(t,t)));
				a=_mm_srli_epi16(_mm_add_epi16(a,_mm_loadu_si128(noise)),7);
				b=_mm_srli_epi16(_mm_add_epi16(b,_mm_loadu_si128(noise+1)),7);
				a=_mm_packus_epi16(a,b);
				if (x>=x0 && x+4<=x1) { _mm_storeu_si128((__m128i *)(line+x),a); continue; }
				uint32_t four[4];
				_mm_storeu_si128((__m128i *)four,a);
				for (int k=0;k<4;k++) if (x+k>=x0 && x+k<x1) line[x+k]=four[k];
			}
		}
	}
}
