/* Names as people look for them: capitals and accents do not matter, and 2 comes before 10. */
static int letter(const char **p)
{
	/* U+00C0 to U+017F without their accents. */
	static const char plain[]="aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty"
		"aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllll"
		"nnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
	_Static_assert(sizeof plain==192+1,"one letter for each");
	const unsigned char *c=(const unsigned char *)*p;
	if (!*c) return 0;
	if (*c>=0xc3 && *c<=0xc5 && (c[1]&0xc0)==0x80) {
		*p+=2;
		return plain[((*c&31)<<6|(c[1]&63))-0xc0];
	}
	(*p)++;
	return *c>='A' && *c<='Z'?*c+32:*c;
}

static int like(const char *name,const char *part)
{
	do {
		const char *a=name,*b=part;
		for (int want;;) {
			if (!(want=letter(&b))) return 1;
			if (letter(&a)!=want) break;
		}
	} while (letter(&name));
	return 0;
}

static int by_name(const char *a,const char *b)
{
	for (;;) {
		if (*a>='0' && *a<='9' && *b>='0' && *b<='9') {
			char *x,*y;
			unsigned long long m=strtoull(a,&x,10),n=strtoull(b,&y,10);
			if (m!=n) return m<n?-1:1;
			a=x; b=y;
			continue;
		}
		int m=letter(&a),n=letter(&b);
		if (m!=n) return m-n;
		if (!m) return 0;
	}
}
