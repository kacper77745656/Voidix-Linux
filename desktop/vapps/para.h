/* A text of several lines, broken at the spaces. Included by a window after its `static struct vui ui`. */
static int para(int x, int y, int w, const char *t, int px, uint32_t col, int weight, int draw)      /* returns its height */
{
	int lh = px * 3 / 2, n = 0;
	char line[600];
	while (*t) {
		size_t fit = 0, i = 0;
		while (t[i]) {
			size_t e = i;
			while (t[e] == ' ') e++;
			while (t[e] && t[e] != ' ') e++;
			if (e >= sizeof line) { if (!fit) fit = sizeof line - 1; break; }
			memcpy(line, t, e);
			line[e] = 0;
			if (vk_text_width(ui.font, weight, px, line) > w && fit) break;
			fit = i = e;
		}
		memcpy(line, t, fit);
		line[fit] = 0;
		if (draw) vui_text(&ui, x, y + n * lh, lh, line, px, col, weight, w);
		n++;
		t += fit;
		while (*t == ' ') t++;
	}
	return n * lh;
}
