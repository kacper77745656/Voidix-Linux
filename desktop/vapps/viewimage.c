#define _GNU_SOURCE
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
	cairo_surface_t *pixels;
	uint8_t *data;
	int width, height, stride, orientation;
};

static int dimensions(unsigned w, unsigned h)
{
	return w && h && w <= 32767 && h <= 32767 && (uint64_t)w * h <= (64u << 20);
}

static int allocate(struct image *im, unsigned w, unsigned h)
{
	if (!dimensions(w, h)) return -1;
	im->pixels = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)w, (int)h);
	if (cairo_surface_status(im->pixels) != CAIRO_STATUS_SUCCESS) return -1;
	im->data = cairo_image_surface_get_data(im->pixels);
	im->stride = cairo_image_surface_get_stride(im->pixels);
	im->width = (int)w;
	im->height = (int)h;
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
	uint8_t *mono = gray && transform ? malloc((size_t)im->width * 2) : NULL;
	int ok = transform && (!gray || mono);
	for (int y = 0; ok && y < im->height; y++) {
		uint8_t *row = im->data + (size_t)y * im->stride;
		if (gray)
			for (int x = 0; x < im->width; x++) { mono[2 * x] = row[4 * x]; mono[2 * x + 1] = row[4 * x + 3]; }
		cmsDoTransform(transform, gray ? mono : row, row, (cmsUInt32Number)im->width);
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
	for (int y = 0; y < im->height; y++) {
		uint8_t *p = im->data + (size_t)y * im->stride;
		for (int x = 0; x < im->width; x++, p += 4) {
			unsigned a = p[3];
			if (a == 255) continue;
			for (int k = 0; k < 3; k++) p[k] = (p[k] * a + 127) / 255;
		}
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
		for (unsigned y = 0; y < h; y++) png_read_row(png, im->data + (size_t)y * im->stride, NULL);
	png_read_end(png, NULL);
	color_rgb(im, icc, icc_size, gray);
	png_destroy_read_struct(&png, &info, NULL);
	premultiply(im);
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
	for (int y = 0; y < im->height; y++) {
		uint8_t *p = im->data + (size_t)y * im->stride;
#ifdef VIEWER_LCMS
		if (transform) {
			cmsDoTransform(transform, p, p, (cmsUInt32Number)im->width);
			for (int x = 0; x < im->width; x++) p[4 * x + 3] = 255;
			continue;
		}
#endif
		cmyk_row(p, im->width, inverted);
	}
#ifdef VIEWER_LCMS
	if (transform) cmsDeleteTransform(transform);
	if (dst) cmsCloseProfile(dst);
	if (src) cmsCloseProfile(src);
#endif
}

static int decode_jpeg(struct image *im, const uint8_t *data, size_t size)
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
	if (allocate(im, r->jpeg.image_width, r->jpeg.image_height)) goto done;
	for (jpeg_saved_marker_ptr m = r->jpeg.marker_list; m; m = m->next)
		if (m->marker == JPEG_APP0 + 1 && m->data_length >= 6 && !memcmp(m->data, "Exif\0\0", 6)) {
			im->orientation = orientation(m->data, m->data_length);
			break;
		}
	jpeg_read_icc_profile(&r->jpeg, &r->icc, &r->icc_size);
	int gray = r->jpeg.jpeg_color_space == JCS_GRAYSCALE;
	int is_cmyk = r->jpeg.jpeg_color_space == JCS_CMYK || r->jpeg.jpeg_color_space == JCS_YCCK;
	r->jpeg.out_color_space = is_cmyk ? JCS_CMYK : JCS_EXT_BGRA;
	jpeg_start_decompress(&r->jpeg);
	while (r->jpeg.output_scanline < r->jpeg.output_height) {
		JSAMPROW p = im->data + (size_t)r->jpeg.output_scanline * im->stride;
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
	if (WebPGetFeatures(data, size, &f) != VP8_STATUS_OK || f.has_animation || allocate(im, f.width, f.height)) return -1;
	if (!WebPDecodeBGRAInto(data, size, im->data, (size_t)im->stride * im->height, im->stride)) return -1;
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
	premultiply(im);
	return 0;
}

int view_open(struct view_document *doc, const char *file, char *error, size_t cap)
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
		im->orientation = 1;
		if (!png_sig_cmp(data, 0, 8)) ok = decode_png(im, data, size);
		else if (data[0] == 0xff && data[1] == 0xd8) ok = decode_jpeg(im, data, size);
		else if (!memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4)) ok = decode_webp(im, data, size);
	}
	munmap((void *)data, size);
	if (ok) {
		if (im && im->pixels) cairo_surface_destroy(im->pixels);
		free(im);
		snprintf(error, cap, "Cannot decode this image. Try Open with Chromium in Files.");
		return -1;
	}
	cairo_surface_mark_dirty(im->pixels);
	doc->backend = im;
	doc->pages = 1;
	doc->width = im->orientation >= 5 ? im->height : im->width;
	doc->height = im->orientation >= 5 ? im->width : im->height;
	return 0;
}

int view_page(struct view_document *doc, int page) { (void)doc; return page == 0 ? 0 : -1; }

void view_paint(const struct view_document *doc, cairo_t *cr, double scale)
{
	const struct image *im = doc->backend;
	double w = im->width, h = im->height;
	const cairo_matrix_t orient[] = {
		{ 1, 0, 0, 1, 0, 0 }, { -1, 0, 0, 1, w, 0 }, { -1, 0, 0, -1, w, h }, { 1, 0, 0, -1, 0, h },
		{ 0, 1, 1, 0, 0, 0 }, { 0, 1, -1, 0, h, 0 }, { 0, -1, -1, 0, h, w }, { 0, -1, 1, 0, 0, w },
	};
	cairo_scale(cr, scale, scale);
	cairo_transform(cr, &orient[im->orientation - 1]);
	cairo_set_source_surface(cr, im->pixels, 0, 0);
	cairo_pattern_t *pattern = cairo_get_source(cr);
	cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
	cairo_pattern_set_filter(pattern, scale == 1 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BEST);
	cairo_paint(cr);
}

void view_close(struct view_document *doc)
{
	struct image *im = doc->backend;
	if (im) {
		cairo_surface_destroy(im->pixels);
		free(im);
	}
	*doc = (struct view_document){ 0 };
}
