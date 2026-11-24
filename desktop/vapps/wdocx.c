/* wdocx: Writer's export to Word (.docx, Office Open XML; maintainer, 2026-11-24: "export in a widely accepted file", his own
 * files stay .vxd). Everything Writer keeps goes across: bold, italic, underline, size, colour, alignment, line spacing,
 * bullet and numbered lists (a numbered list starts again at 1 after any other paragraph, as in Writer) and the three
 * headings (Word's own Heading 1-3 styles, at Writer's sizes, so Word's navigation pane sees them). The font is Inter, as in
 * Writer; a computer without Inter shows Word's stand-in. Only the export: Writer does not read .docx. */
#include "wdocx.h"
#include "vzip.h"
#include <stdlib.h>
#include <string.h>

#define W_NS "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\""

static const char content_types[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
	"<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
	"<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	"<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
	"<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
	"<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>"
	"</Types>";

static const char root_rels[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
	"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
	"</Relationships>";

static const char doc_rels[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
	"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
	"<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>"
	"</Relationships>";

static int same(struct wd_style a, struct wd_style b) { return a.flags == b.flags && a.size == b.size && a.col == b.col; }

/* One run of letters with one look. `head`: the paragraph is a heading, whose style already gives the size and bold. */
static void run(struct vbuf *b, const struct wdoc *d, size_t from, size_t to, struct wd_style st, int head, const uint32_t *pal)
{
	vbuf_puts(b, "<w:r><w:rPr>");
	if (!head && (st.flags & WD_BOLD)) vbuf_puts(b, "<w:b/>");
	if (st.flags & WD_ITALIC) vbuf_puts(b, "<w:i/>");
	if (st.col && st.col < WD_NCOLOURS) vbuf_printf(b, "<w:color w:val=\"%06X\"/>", (unsigned)(pal[st.col] & 0xffffff));
	if (!head) vbuf_printf(b, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", st.size * 2, st.size * 2);
	if (st.flags & WD_UNDER) vbuf_puts(b, "<w:u w:val=\"single\"/>");
	vbuf_puts(b, "</w:rPr>");
	size_t s = from;
	for (size_t i = from; i <= to; i++) {
		if (i < to && d->buf[i] != '\t') continue;
		if (i > s) {
			vbuf_puts(b, "<w:t xml:space=\"preserve\">");
			vbuf_xml(b, d->buf + s, i - s);
			vbuf_puts(b, "</w:t>");
		}
		if (i < to) vbuf_puts(b, "<w:tab/>");
		s = i + 1;
	}
	vbuf_puts(b, "</w:r>");
}

unsigned char *wd_docx(const struct wdoc *d, const uint32_t pal[WD_NCOLOURS], const int head_pt[3], size_t *n)
{
	struct vbuf doc = { 0 }, num = { 0 }, sty = { 0 };
	/* the document */
	vbuf_puts(&doc, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:document " W_NS "><w:body>");
	int nlists = 0;                                       /* numbered lists so far: each gets its own numbering (num id 2 + k) */
	static const char *const jc[4] = { "left", "center", "right", "both" };
	for (int p = 0; p < d->npara; p++) {
		const struct wd_para *pa = &d->para[p];
		size_t s = (size_t)pa->start, e = wd_para_end(d, p);
		vbuf_puts(&doc, "<w:p><w:pPr>");
		if (pa->head >= 1 && pa->head <= 3) vbuf_printf(&doc, "<w:pStyle w:val=\"Heading%d\"/>", pa->head);
		if (pa->list == WL_BULLET) vbuf_puts(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr>");
		else if (pa->list == WL_NUMBER) {
			if (p == 0 || d->para[p - 1].list != WL_NUMBER) nlists++;
			vbuf_printf(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"%d\"/></w:numPr>", 1 + nlists);
		}
		vbuf_printf(&doc, "<w:spacing w:after=\"120\" w:line=\"%d\" w:lineRule=\"auto\"/>", 240 * (pa->spacing ? pa->spacing : WD_DEF_SPACING) / 100);
		vbuf_printf(&doc, "<w:jc w:val=\"%s\"/>", jc[pa->align < 4 ? pa->align : 0]);
		vbuf_puts(&doc, "</w:pPr>");
		int head = pa->head >= 1 && pa->head <= 3;
		size_t r0 = s;
		for (size_t i = s; i <= e; i++)
			if (i == e || !same(d->sty[i], d->sty[r0])) {
				if (i > r0) run(&doc, d, r0, i, d->sty[r0], head, pal);
				r0 = i;
			}
		vbuf_puts(&doc, "</w:p>");
	}
	vbuf_puts(&doc, "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/>"
	                "<w:pgMar w:top=\"1440\" w:right=\"1440\" w:bottom=\"1440\" w:left=\"1440\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/>"
	                "</w:sectPr></w:body></w:document>");
	/* the lists: 1 bullets, 2.. one per numbered list, each starting at 1 */
	vbuf_puts(&num, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:numbering " W_NS ">"
	                "<w:abstractNum w:abstractNumId=\"0\"><w:multiLevelType w:val=\"singleLevel\"/><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/>"
	                "<w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"\xe2\x80\xa2\"/><w:lvlJc w:val=\"left\"/>"
	                "<w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>"
	                "<w:abstractNum w:abstractNumId=\"1\"><w:multiLevelType w:val=\"singleLevel\"/><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/>"
	                "<w:numFmt w:val=\"decimal\"/><w:lvlText w:val=\"%1.\"/><w:lvlJc w:val=\"left\"/>"
	                "<w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>"
	                "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
	for (int k = 1; k <= nlists; k++)
		vbuf_printf(&num, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"1\"/>"
		                  "<w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"1\"/></w:lvlOverride></w:num>", 1 + k);
	vbuf_puts(&num, "</w:numbering>");
	/* the styles: Inter at Writer's 12 pt, the three headings */
	vbuf_printf(&sty, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:styles " W_NS ">"
	                  "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Inter\" w:hAnsi=\"Inter\" w:cs=\"Inter\" w:eastAsia=\"Inter\"/>"
	                  "<w:color w:val=\"%06X\"/><w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/><w:lang w:val=\"en-GB\"/></w:rPr></w:rPrDefault>"
	                  "<w:pPrDefault/></w:docDefaults>"
	                  "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>",
	            (unsigned)(pal[0] & 0xffffff), WD_DEF_SIZE * 2, WD_DEF_SIZE * 2);
	for (int h = 1; h <= 3; h++)
		vbuf_printf(&sty, "<w:style w:type=\"paragraph\" w:styleId=\"Heading%d\"><w:name w:val=\"heading %d\"/>"
		                  "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
		                  "<w:pPr><w:keepNext/><w:spacing w:before=\"240\"/><w:outlineLvl w:val=\"%d\"/></w:pPr>"
		                  "<w:rPr><w:b/><w:bCs/><w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/></w:rPr></w:style>",
		            h, h, h - 1, head_pt[h - 1] * 2, head_pt[h - 1] * 2);
	vbuf_puts(&sty, "</w:styles>");
	unsigned char *out = NULL;
	if (!doc.failed && !num.failed && !sty.failed) {
		struct vzip z;
		vzip_init(&z);
		vzip_add(&z, "[Content_Types].xml", content_types, sizeof content_types - 1);
		vzip_add(&z, "_rels/.rels", root_rels, sizeof root_rels - 1);
		vzip_add(&z, "word/_rels/document.xml.rels", doc_rels, sizeof doc_rels - 1);
		vzip_add(&z, "word/document.xml", doc.p, doc.len);
		vzip_add(&z, "word/styles.xml", sty.p, sty.len);
		vzip_add(&z, "word/numbering.xml", num.p, num.len);
		out = vzip_finish(&z, n);
	}
	free(doc.p);
	free(num.p);
	free(sty.p);
	return out;
}
