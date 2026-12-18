/* wdocx: Writer's export to Word (.docx, Office Open XML; maintainer, 2026-11-24: "export in a widely accepted file", his own
 * files stay .vxd). Everything Writer keeps goes across: bold, italic, underline, size, colour, alignment, line spacing,
 * bullet and numbered lists (a numbered list starts again at 1 after any other paragraph, as in Writer) and the three
 * headings (Word's own Heading 1-3 styles, at Writer's sizes, so Word's navigation pane sees them). The font is Inter, as in
 * Writer; a computer without Inter shows Word's stand-in. Only the export: Writer does not read .docx. */
#include "wdocx.h"
#include "vzip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_NS "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\""

static const char content_types[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
	"<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
	"<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	"<Default Extension=\"png\" ContentType=\"image/png\"/>"
	"<Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>"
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
	;

static const char *extension(const struct wd_image *im) { return im->data[0] == 0xff ? "jpg" : "png"; }

static void picture(struct vbuf *doc, const struct wd_image *im, int id, int serial, int cols)
{
	int width, height;
	wd_image_size(im, cols ? 602/cols-16 : 602, &width, &height);
	int x = width*9525, y = height*9525;
	vbuf_printf(doc,
		"<w:r><w:drawing><wp:inline xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
		"xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
		"xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
		"<wp:extent cx=\"%d\" cy=\"%d\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/>"
		"<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
		"<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
		"<pic:nvPicPr><pic:cNvPr id=\"0\" name=\"image%d.%s\"/><pic:cNvPicPr/></pic:nvPicPr>"
		"<pic:blipFill><a:blip r:embed=\"img%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
		"<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>"
		"<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
		"</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>",
		x,y,serial,serial,id,extension(im),id,x,y);
}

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
	struct vbuf doc = { 0 }, num = { 0 }, sty = { 0 }, rels = { 0 };
	vbuf_puts(&rels,doc_rels);
	unsigned char used[WD_IMAGES+1] = {0};
	int serial = 0;
	/* the document */
	vbuf_puts(&doc, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:document " W_NS "><w:body>");
	int nlists = 0;                                       /* numbered lists so far: each gets its own numbering (num id 2 + k) */
	static const char *const jc[4] = { "left", "center", "right", "both" };
	for (int p = 0; p < d->npara; p++) {
		const struct wd_para *pa = &d->para[p];
		size_t s = (size_t)pa->start, e = wd_para_end(d, p);
		if (pa->cols) {
			if (!pa->cell) {
				if (p == 0 || d->para[p-1].cols != pa->cols) {
					vbuf_puts(&doc,"<w:tbl><w:tblPr><w:tblW w:w=\"9026\" w:type=\"dxa\"/><w:tblBorders>");
					static const char *edges[] = {"top","left","bottom","right","insideH","insideV"};
					for (int i=0; i<6; i++)
						vbuf_printf(&doc,"<w:%s w:val=\"single\" w:sz=\"4\" w:color=\"8493A5\"/>",edges[i]);
					vbuf_puts(&doc,"</w:tblBorders></w:tblPr><w:tblGrid>");
					for (int i=0; i<pa->cols; i++) vbuf_printf(&doc,"<w:gridCol w:w=\"%d\"/>",9026/pa->cols);
					vbuf_puts(&doc,"</w:tblGrid>");
				}
				vbuf_puts(&doc,"<w:tr><w:trPr><w:cantSplit/></w:trPr>");
			}
			vbuf_printf(&doc,"<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/></w:tcPr>",9026/pa->cols);
		}
		vbuf_puts(&doc, "<w:p><w:pPr>");
		if (pa->head >= 1 && pa->head <= 3) vbuf_printf(&doc, "<w:pStyle w:val=\"Heading%d\"/>", pa->head);
		if (pa->page) vbuf_puts(&doc,"<w:pageBreakBefore/>");
		if (pa->list == WL_BULLET) vbuf_puts(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr>");
		else if (pa->list == WL_NUMBER) {
			if (p == 0 || d->para[p - 1].list != WL_NUMBER) nlists++;
			vbuf_printf(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"%d\"/></w:numPr>", 1 + nlists);
		}
		vbuf_printf(&doc, "<w:spacing w:after=\"120\" w:line=\"%d\" w:lineRule=\"auto\"/>", 240 * (pa->spacing ? pa->spacing : WD_DEF_SPACING) / 100);
		vbuf_printf(&doc, "<w:jc w:val=\"%s\"/>", jc[pa->align < 4 ? pa->align : 0]);
		vbuf_puts(&doc, "</w:pPr>");
		int head = pa->head >= 1 && pa->head <= 3;
		for (size_t i=s; i<e;) {
			int id = d->sty[i].image;
			if (id) {
				const struct wd_image *im = d->images+id-1;
				if (!used[id]) vbuf_printf(&rels,"<Relationship Id=\"img%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"media/image%d.%s\"/>",id,id,extension(im));
				used[id] = 1;
				picture(&doc,im,id,++serial,pa->cols);
				i += 3;
			} else {
				size_t j=i+1;
				while (j<e && !d->sty[j].image && same(d->sty[i],d->sty[j])) j++;
				run(&doc,d,i,j,d->sty[i],head,pal);
				i=j;
			}
		}
		vbuf_puts(&doc, "</w:p>");
		if (pa->cols) {
			vbuf_puts(&doc,"</w:tc>");
			if (pa->cell+1 == pa->cols) {
				vbuf_puts(&doc,"</w:tr>");
				if (p+1 == d->npara || d->para[p+1].cols != pa->cols) vbuf_puts(&doc,"</w:tbl>");
			}
		}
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
	vbuf_puts(&rels,"</Relationships>");
	if (!doc.failed && !num.failed && !sty.failed && !rels.failed) {
		struct vzip z;
		vzip_init(&z);
		vzip_add(&z, "[Content_Types].xml", content_types, sizeof content_types - 1);
		vzip_add(&z, "_rels/.rels", root_rels, sizeof root_rels - 1);
		vzip_add(&z, "word/_rels/document.xml.rels", rels.p, rels.len);
		for (int i=1; i<=WD_IMAGES; i++) if (used[i]) {
			const struct wd_image *im = &d->images[i-1];
			char name[48];
			snprintf(name,sizeof name,"word/media/image%d.%s",i,extension(im));
			vzip_add(&z,name,im->data,im->len);
		}
		vzip_add(&z, "word/document.xml", doc.p, doc.len);
		vzip_add(&z, "word/styles.xml", sty.p, sty.len);
		vzip_add(&z, "word/numbering.xml", num.p, num.len);
		out = vzip_finish(&z, n);
	}
	free(rels.p);
	free(doc.p);
	free(num.p);
	free(sty.p);
	return out;
}
