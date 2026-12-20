static void guitar_begin(int record_take)
{
	if (job!=IDLE || DOC.tracks>=TRACKS || DOC.n>=CLIPS) return;
	if (DOC.tracks && (src.rate<8000 || src.rate>192000)) {
		strcpy(message,"Use an 8 to 192 kHz project for live guitar."); refresh(); return;
	}
	guitar_active=1; guitar_record=record_take; guitar_peak=guitar_key=guitar_limiting=0;
	start(RECORD,DOC.a,DOC.a);
	if (job!=RECORD) guitar_active=0;
}

static void guitar_panel(int w,int h)
{
	int x=(w-732)/2,y=(h-400)/2,s=ui.s;
	int live=job==RECORD,recording=live && guitar_record;
	vk_rrect_border(ui.cv,x*s,y*s,732*s,400*s,16*s,s,C_PANEL,C_BORDER);
	x+=22;
	label(x,y+13,480,"Guitar   /   Mustang Micro Plus",20,C_TEXT);
	if (button(x+580,y+12,108,live?"Stop":"Close",0,1)) {
		if (live) cancel=1;
		else { page=MAIN; message[0]=0; refresh(); }
		return;
	}
	label(x,y+60,688,"Use a clean amp preset, wired headphones and a USB data cable. Turn on the mic switch.",14,C_TEXT2);
	for (int i=0;i<G_COUNT;i++) if (button(x+i*116,y+102,108,guitar_names[i],guitar_tone==i,1)) {
		guitar_tone=i; refresh();
	}
	int tone=guitar_tone;
	if (tone==G_NYLON || tone==G_STEEL) {
		int have=guitar_samples[tone]!=NULL;
		if (button(x,y+143,112,"Strum",!guitar_sampled,1)) { guitar_sampled=0; refresh(); }
		if (button(x+120,y+143,156,"Picked notes",guitar_sampled && have,have)) { guitar_sampled=1; refresh(); }
		const char *help=!have?"Picked notes requires the local guitar bank.":
			guitar_sampled?"Play one note at a time to trigger guitar samples.":"Body model for chords, bends and slides.";
		label(x+290,y+143,398,help,14,C_TEXT);
	} else {
		static const char *notes[G_COUNT]={"Amp signal with input gain.",NULL,NULL,
			"Soft saturation and tape wobble.","Grainy, reduced-resolution guitar.","Detuned tape blended with your original signal."};
		label(x,y+143,680,notes[tone],14,C_TEXT);
	}
	for (int i=0;i<3;i++) {
		atomic_int *v=i==0?&guitar_boost:i==1?&guitar_mix:&guitar_gain;
		int amount=*v,left=x+i*235;
		char name[64];
		if (!i) snprintf(name,sizeof name,"Input gain   +%d dB",amount);
		else snprintf(name,sizeof name,"%s   %d%%",i==1?"Effect mix":"Output",amount);
		label(left,y+182,216,name,14,C_TEXT);
		if (vui_slider(&ui,box(left,y+207,216,25),&amount,i==0?30:i==1?100:150)) { *v=amount; refresh(); }
	}
	char reading[64]="Output";
	int key=guitar_key;
	if (live && guitar_limiting) strcpy(reading,"Limiting");
	else if (live && key && guitar_sampled) snprintf(reading,sizeof reading,"%s%d",roots[key%12],key/12-1);
	label(x,y+248,76,reading,14,live && guitar_limiting?C_DANGER:C_TEXT);
	level_meter(x+76,y+256,608,13,live?guitar_peak:0);
	if (button(x,y+294,200,live?"Stop input":"Monitor",live?0:1,1)) {
		if (live) cancel=1; else guitar_begin(0);
	}
	if (button(x+214,y+294,200,recording?"Finish take":"Record take",2,1)) {
		if (recording) cancel=1;
		else if (live) { guitar_record=1; refresh(); }
		else guitar_begin(1);
	}
	char text[128];
	if (recording) snprintf(text,sizeof text,"Recording   %.1f s",(double)(position-from)/(DOC.tracks?src.rate:48000));
	else strcpy(text,live?"Monitoring   ·   Space stops":"Ready   ·   input off");
	label(x+436,y+294,250,text,15,recording?C_DANGER:C_TEXT);
	label(x,y+348,688,*message?message:"Monitor to try tones. Record take saves the processed guitar to a new audio track.",14,C_TEXT);
}
