#define _GNU_SOURCE
/* The Image Viewer's side of viewer.c: a PNG, JPEG or WebP file into pixels (libpng, libjpeg-turbo, libwebp; colour profiles
   by lcms2), and those onto the window (vkit's own scaler, 2026-12-26: cairo took half a second for each picture, also for
   every step of a drag). */
#include "viewer.h"
#include "vk.h"
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <jpeglib.h>
#include <png.h>
#include <webp/decode.h>
#include <webp/demux.h>
#ifdef VIEWER_LCMS
#include <lcms2.h>
#endif

const char viewer_name[] = "Image Viewer", viewer_id[] = "image";
const char viewer_empty[] = "Drop a PNG, JPEG or WebP image here from Files.";
const int viewer_icon = VK_ICON_IMAGE;

struct image {
	struct vk_image im;            /* the pixels, the right way up, premultiplied */
	int width, height;             /* the picture's own size, the right way up */
	int orientation;               /* how the file has it (Exif, 1 .. 8; 1 once the pixels are turned) */
	/* A photo has more pixels than the screen: a JPEG is read at a half, a quarter or an eighth of its size while that is
	   enough. The file's bytes are kept then (a tenth of the pixels they stand for), to read it again when it is zoomed. */
	int less;                      /* 1, 2, 4 or 8 */
	uint8_t *file;
	size_t size;
};

static int allocate(struct image *im, unsigned w, unsigned h)
{
	if (!w || !h || w > 32767 || h > 32767 || (uint64_t)w * h > (64u << 20)) return -1;
	im->im = (struct vk_image){ .w = (int)w, .h = (int)h, .pix = malloc((size_t)w * h * 4) };
	return im->im.pix ? 0 : -1;
}

static uint8_t *row_of(const struct image *im, unsigned y) { return (uint8_t *)(im->im.pix + (size_t)y * (size_t)im->im.w); }

/* Turn the pixels the right way up, a square at a time (whole columns would miss the processor's cache at every pixel). */
static int turn(struct image *im)
{
	int o = im->orientation, w = im->im.w, h = im->im.h, swap = o >= 5, nw = swap ? h : w, nh = swap ? w : h;
	if (o == 1) return 0;
	uint32_t *to = malloc((size_t)nw * (size_t)nh * 4);
	if (!to) return -1;
	for (int by = 0; by < h; by += 32)
		for (int bx = 0; bx < w; bx += 32)
			for (int y = by; y < h && y < by + 32; y++) {
				const uint32_t *s = im->im.pix + (size_t)y * (size_t)w;
				int mirrored = o == 2 || o == 3 || o == 7 || o == 8, down = o == 3 || o == 4 || o == 6 || o == 7 ? h - 1 - y : y;
				for (int x = bx; x < w && x < bx + 32; x++) {
					int along = mirrored ? w - 1 - x : x;
					to[swap ? (size_t)along * (size_t)nw + (size_t)down : (size_t)down * (size_t)nw + (size_t)along] = s[x];
				}
			}
	free(im->im.pix);
	im->im = (struct vk_image){ .w = nw, .h = nh, .pix = to };
	im->orientation = 1;
	return 0;
}

static unsigned exif16(const uint8_t *p, int le)
{
	return le ? p[0] | (unsigned)p[1] << 8 : (unsigned)p[0] << 8 | p[1];
}

static int orientation(const uint8_t *p, size_t n)
{
	if (n >= 6 && !memcmp(p, "Exif\0\0", 6)) { p += 6; n -= 6; }
	if (n < 8) return 1;
	int le = p[0] == 'I' && p[1] == 'I';
	if ((!le && (p[0] != 'M' || p[1] != 'M')) || exif16(p + 2, le) != 42) return 1;
	uint32_t off = le ? exif16(p + 4, le) | (uint32_t)exif16(p + 6, le) << 16
	                  : (uint32_t)exif16(p + 4, le) << 16 | exif16(p + 6, le);
	if (off > n - 2) return 1;
	unsigned count = exif16(p + off, le);
	p += (size_t)off + 2;
	n -= (size_t)off + 2;
	for (unsigned i = 0; i < count && n >= 12; i++, p += 12, n -= 12) {
		if (exif16(p, le) != 0x112 || exif16(p + 2, le) != 3) continue;
		unsigned value = exif16(p + 8, le);
		return value >= 1 && value <= 8 ? (int)value : 1;
	}
	return 1;
}

/* The compositor displays 8-bit sRGB. Convert tagged inputs before compositing alpha. */
static int color_rgb(struct image *im, const void *profile, size_t n, int gray)
{
#ifdef VIEWER_LCMS
	if (!profile || !n || n > (4u << 20)) return 0;
	cmsHPROFILE src = cmsOpenProfileFromMem(profile, (cmsUInt32Number)n);
	if (!src) return 0;
	cmsHPROFILE dst = cmsCreate_sRGBProfile();
	cmsHTRANSFORM transform = dst && cmsGetColorSpace(src) == (gray ? cmsSigGrayData : cmsSigRgbData) ?
		cmsCreateTransform(src, gray ? TYPE_GRAYA_8 : TYPE_BGRA_8, dst, TYPE_BGRA_8,
		                   INTENT_PERCEPTUAL, cmsFLAGS_COPY_ALPHA) : NULL;
	uint8_t *mono = gray && transform ? malloc((size_t)im->im.w * 2) : NULL;
	int ok = transform && (!gray || mono);
	for (int y = 0; ok && y < im->im.h; y++) {
		uint8_t *row = row_of(im, (unsigned)y);
		if (gray)
			for (int x = 0; x < im->im.w; x++) { mono[2 * x] = row[4 * x]; mono[2 * x + 1] = row[4 * x + 3]; }
		cmsDoTransform(transform, gray ? mono : row, row, (cmsUInt32Number)im->im.w);
	}
	free(mono);
	if (transform) cmsDeleteTransform(transform);
	if (dst) cmsCloseProfile(dst);
	cmsCloseProfile(src);
	return ok;
#else
	(void)im; (void)profile; (void)n; (void)gray;
	return 0;
#endif
}

static void premultiply(struct image *im)
{
	uint32_t *p = im->im.pix;
	for (size_t n = (size_t)im->im.w * (size_t)im->im.h; n; n--, p++) {
		uint32_t v = *p, a = v >> 24;
		if (a == 255) continue;
		*p = a << 24 | (((v >> 16 & 255) * a + 127) / 255) << 16 | (((v >> 8 & 255) * a + 127) / 255) << 8 | ((v & 255) * a + 127) / 255;
	}
}

struct reader { const uint8_t *next; size_t left; };

static void png_read_bytes(png_structp png, png_bytep out, png_size_t n)
{
	struct reader *r = png_get_io_ptr(png);
	if (n > r->left) png_error(png, "truncated image");
	memcpy(out, r->next, n);
	r->next += n;
	r->left -= n;
}

static int decode_png(struct image *im, const uint8_t *data, size_t size)
{
	png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (!png) return -1;
	png_infop info = png_create_info_struct(png);
	if (!info || setjmp(png_jmpbuf(png))) { png_destroy_read_struct(&png, &info, NULL); return -1; }
	struct reader reader = { data, size };
	png_set_read_fn(png, &reader, png_read_bytes);
	png_set_user_limits(png, 32767, 32767);
	png_set_chunk_malloc_max(png, 4u << 20);
	png_read_info(png, info);
	unsigned w = png_get_image_width(png, info), h = png_get_image_height(png, info);
	int type = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
	int gray = type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA;
	int alpha = (type & PNG_COLOR_MASK_ALPHA) || png_get_valid(png, info, PNG_INFO_tRNS);
	char *name;
	int compression;
	png_bytep icc = NULL;
	png_uint_32 icc_size = 0;
	png_get_iCCP(png, info, &name, &compression, &icc, &icc_size);
	if (!icc) {
		double gamma;
		if (png_get_gAMA(png, info, &gamma) && gamma > 0) png_set_gamma(png, 2.2, gamma);
	}
	png_bytep exif;
	png_uint_32 exif_size;
	if (png_get_eXIf_1(png, info, &exif_size, &exif)) im->orientation = orientation(exif, exif_size);
	if (allocate(im, w, h)) { png_destroy_read_struct(&png, &info, NULL); return -1; }
	if (type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
	if (gray && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
	if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
	if (depth == 16) png_set_scale_16(png);
	if (gray) png_set_gray_to_rgb(png);
	if (!alpha) png_set_add_alpha(png, 255, PNG_FILLER_AFTER);
	png_set_bgr(png);
	int passes = png_set_interlace_handling(png);
	png_read_update_info(png, info);
	if (png_get_rowbytes(png, info) != w * 4u) png_error(png, "invalid image row");
	for (int pass = 0; pass < passes; pass++)
		for (unsigned y = 0; y < h; y++) png_read_row(png, row_of(im, y), NULL);
	png_read_end(png, NULL);
	color_rgb(im, icc, icc_size, gray);
	png_destroy_read_struct(&png, &info, NULL);
	if (alpha) premultiply(im);
	return 0;
}

struct jpeg_read {
	struct jpeg_decompress_struct jpeg;
	struct jpeg_error_mgr err;
	jmp_buf back;
	uint8_t *icc;
	unsigned icc_size;
};

static void jpeg_failed(j_common_ptr jpeg)
{
	struct jpeg_read *r = jpeg->client_data;
	longjmp(r->back, 1);
}

static void cmyk_row(uint8_t *p, int width, int inverted)
{
	for (int x = 0; x < width; x++, p += 4) {
		unsigned c = inverted ? p[0] : 255 - p[0], m = inverted ? p[1] : 255 - p[1];
		unsigned y = inverted ? p[2] : 255 - p[2], k = inverted ? p[3] : 255 - p[3];
		p[0] = (y * k + 127) / 255;
		p[1] = (m * k + 127) / 255;
		p[2] = (c * k + 127) / 255;
		p[3] = 255;
	}
}

static void cmyk(struct image *im, struct jpeg_read *r)
{
	int inverted = r->jpeg.saw_Adobe_marker;
#ifdef VIEWER_LCMS
	cmsHPROFILE src = r->icc && r->icc_size <= (4u << 20) ? cmsOpenProfileFromMem(r->icc, r->icc_size) : NULL;
	cmsHPROFILE dst = src ? cmsCreate_sRGBProfile() : NULL;
	cmsHTRANSFORM transform = dst && cmsGetColorSpace(src) == cmsSigCmykData ?
		cmsCreateTransform(src, inverted ? TYPE_CMYK_8_REV : TYPE_CMYK_8, dst, TYPE_BGRA_8, INTENT_PERCEPTUAL, 0) : NULL;
#endif
	for (int y = 0; y < im->im.h; y++) {
		uint8_t *p = row_of(im, (unsigned)y);
#ifdef VIEWER_LCMS
		if (transform) {
			cmsDoTransform(transform, p, p, (cmsUInt32Number)im->im.w);
			for (int x = 0; x < im->im.w; x++) p[4 * x + 3] = 255;
			continue;
		}
#endif
		cmyk_row(p, im->im.w, inverted);
	}
#ifdef VIEWER_LCMS
	if (transform) cmsDeleteTransform(transform);
	if (dst) cmsCloseProfile(dst);
	if (src) cmsCloseProfile(src);
#endif
}

/* The most a picture of w x h can be made smaller (as libjpeg can) and still have all the pixels that `scale` shows. */
static int least(double scale)
{
	int less = 8;
	while (less > 1 && less * scale > 1.0001) less /= 2;
	return less;
}

static int decode_jpeg(struct image *im, const uint8_t *data, size_t size, double room_w, double room_h)
{
	struct jpeg_read *r = calloc(1, sizeof *r);
	if (!r) return -1;
	r->jpeg.err = jpeg_std_error(&r->err);
	r->err.error_exit = jpeg_failed;
	r->jpeg.client_data = r;
	int result = -1;
	if (setjmp(r->back)) goto done;
	jpeg_create_decompress(&r->jpeg);
	jpeg_mem_src(&r->jpeg, data, size);
	jpeg_save_markers(&r->jpeg, JPEG_APP0 + 1, 0xffff);
	jpeg_save_markers(&r->jpeg, JPEG_APP0 + 2, 0xffff);
	if (jpeg_read_header(&r->jpeg, TRUE) != JPEG_HEADER_OK) goto done;
	for (jpeg_saved_marker_ptr m = r->jpeg.marker_list; m; m = m->next)
		if (m->marker == JPEG_APP0 + 1 && m->data_length >= 6 && !memcmp(m->data, "Exif\0\0", 6)) {
			im->orientation = orientation(m->data, m->data_length);
			break;
		}
	jpeg_read_icc_profile(&r->jpeg, &r->icc, &r->icc_size);
	im->width = (int)r->jpeg.image_width; im->height = (int)r->jpeg.image_height;
	int swap = im->orientation >= 5;
	double w = swap ? im->height : im->width, h = swap ? im->width : im->height;
	im->less = least(room_w / w < room_h / h ? room_w / w : room_h / h);
	r->jpeg.scale_num = 1;
	r->jpeg.scale_denom = (unsigned)im->less;
	jpeg_calc_output_dimensions(&r->jpeg);
	if ((uint64_t)r->jpeg.image_width * r->jpeg.image_height > (64u << 20) ||
	    allocate(im, r->jpeg.output_width, r->jpeg.output_height)) goto done;
	int gray = r->jpeg.jpeg_color_space == JCS_GRAYSCALE;
	int is_cmyk = r->jpeg.jpeg_color_space == JCS_CMYK || r->jpeg.jpeg_color_space == JCS_YCCK;
	r->jpeg.out_color_space = is_cmyk ? JCS_CMYK : JCS_EXT_BGRA;
	jpeg_start_decompress(&r->jpeg);
	while (r->jpeg.output_scanline < r->jpeg.output_height) {
		JSAMPROW p = row_of(im, r->jpeg.output_scanline);
		if (jpeg_read_scanlines(&r->jpeg, &p, 1) != 1) goto done;
	}
	if (!jpeg_finish_decompress(&r->jpeg) || r->err.num_warnings) goto done;
	if (is_cmyk) cmyk(im, r);
	else color_rgb(im, r->icc, r->icc_size, gray);
	result = 0;
done:
	jpeg_destroy_decompress(&r->jpeg);
	free(r->icc);
	free(r);
	return result;
}

static int decode_webp(struct image *im, const uint8_t *data, size_t size)
{
	WebPBitstreamFeatures f;
	if (WebPGetFeatures(data, size, &f) != VP8_STATUS_OK || f.has_animation || allocate(im, (unsigned)f.width, (unsigned)f.height)) return -1;
	if (!WebPDecodeBGRAInto(data, size, row_of(im, 0), (size_t)f.width * (size_t)f.height * 4, f.width * 4)) return -1;
	WebPData webp = { data, size };
	WebPDemuxer *demux = WebPDemux(&webp);
	if (demux) {
		WebPChunkIterator it;
		if (WebPDemuxGetChunk(demux, "EXIF", 1, &it)) {
			im->orientation = orientation(it.chunk.bytes, it.chunk.size);
			WebPDemuxReleaseChunkIterator(&it);
		}
		if (WebPDemuxGetChunk(demux, "ICCP", 1, &it)) {
			color_rgb(im, it.chunk.bytes, it.chunk.size, 0);
			WebPDemuxReleaseChunkIterator(&it);
		}
		WebPDemuxDelete(demux);
	}
	if (f.has_alpha) premultiply(im);
	return 0;
}

int view_open(struct view_document *doc, const char *file, double room_w, double room_h, char *error, size_t cap)
{
	int fd = open(file, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) { snprintf(error, cap, "Cannot open the image: %s.", strerror(errno)); return -1; }
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 12 || st.st_size > (512u << 20)) {
		close(fd);
		snprintf(error, cap, "Choose a regular PNG, JPEG or WebP file under 512 MiB.");
		return -1;
	}
	size_t size = (size_t)st.st_size;
	const uint8_t *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (data == MAP_FAILED) { snprintf(error, cap, "Cannot read the image: %s.", strerror(errno)); return -1; }
	struct image *im = calloc(1, sizeof *im);
	int ok = -1;
	if (im) {
		im->orientation = im->less = 1;
		if (!png_sig_cmp(data, 0, 8)) ok = decode_png(im, data, size);
		else if (data[0] == 0xff && data[1] == 0xd8) ok = decode_jpeg(im, data, size, room_w, room_h);
		else if (!memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4)) ok = decode_webp(im, data, size);
	}
	if (!ok && im->less > 1) {
		im->file = malloc(size);                         /* (not the mapping: that would keep a USB stick from being taken out) */
		if (im->file) { memcpy(im->file, data, size); im->size = size; }
	}
	munmap((void *)data, size);
	if (!ok) {
		if (im->less == 1) { im->width = im->im.w; im->height = im->im.h; }
		if (im->orientation >= 5) { int w = im->width; im->width = im->height; im->height = w; }
		ok = turn(im);
	}
	if (ok) {
		if (im) { free(im->im.pix); free(im->file); }
		free(im);
		snprintf(error, cap, "Cannot decode this image. Try Open with Chromium in Files.");
		return -1;
	}
	doc->backend = im;
	doc->pages = 1;
	doc->width = im->width;
	doc->height = im->height;
	return 0;
}

int view_page(struct view_document *doc, int page) { (void)doc; return page == 0 ? 0 : -1; }

/* The picture is shown bigger than the pixels there are of it: read the file again. (It is let go of once all its pixels are
   there, or when there is no memory for them: then the picture stays as it is.) */
static void read_again(struct image *im, double scale)
{
	struct image to = { .orientation = 1, .less = 1 };
	if (!decode_jpeg(&to, im->file, im->size, im->width * scale, im->height * scale) && !turn(&to)) {
		free(im->im.pix);
		im->im = to.im;
		im->less = to.less;
		if (im->less > 1) return;
	} else free(to.im.pix);
	free(im->file);
	im->file = NULL;
}

void view_paint(struct view_document *doc, struct vk_canvas *c, int x, int y, double scale)
{
	struct image *im = doc->backend;
	if (im->file && im->less * scale > 1.0001) read_again(im, scale);
	vk_image_paint(c, &im->im, x, y, im->width * scale, im->height * scale);
}

void view_close(struct view_document *doc)
{
	struct image *im = doc->backend;
	if (im) {
		free(im->im.pix);
		free(im->file);
		free(im);
	}
	*doc = (struct view_document){ 0 };
}
