/* The shaders of the GPU drawing path (OpenGL ES 2.0, GLSL ES 1.00). Kept in their own header so a small test program can
   compile them without the rest of vcomp.

   All positions are physical screen pixels (y down, pixel i covers i to i+1). The vertex shader turns them into clip
   coordinates for the current target: the screen, or a picture drawn off-screen (a window that fades, a snapshot).
   The fragment shaders get the same pixel position (v_pos, at the middle of the pixel) and work out the smooth edges of
   rounded boxes and lines from it, with the same arithmetic the CPU drawing used (draw.c).

   Pictures from apps and from vcomp's own CPU code are 32 bits per pixel, in memory B, G, R, A (a 0xAARRGGBB value on a
   little-endian machine). They are given to OpenGL as GL_RGBA bytes, so the texture's r, g, b, a are B, G, R, A, and the
   fragment shader puts them back in order with .bgra. A picture drawn by the GPU itself is already in order (u_swap).
   Drawing uses premultiplied alpha blending (GL_ONE, GL_ONE_MINUS_SRC_ALPHA). */
#ifndef VCOMP_GPU_SHADERS_H
#define VCOMP_GPU_SHADERS_H

/* u_res: size of the target; u_org: the screen position of its top left corner; u_flip: 1 for the screen (its first row is
   at clip y +1, as it was in step 4a), -1 for a picture (its first row is at clip y -1, so that a window drawn into one
   has its top in the first row, the way a picture from an app has). */
static const char gpu_vs_src[] =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_uv;\n"
	"uniform vec2 u_res;\n"
	"uniform vec2 u_org;\n"
	"uniform float u_flip;\n"
	"varying vec2 v_uv;\n"
	"varying vec2 v_pos;\n"
	"void main() {\n"
	"	vec2 p = a_pos - u_org;\n"
	"	gl_Position = vec4(p.x / u_res.x * 2.0 - 1.0, (1.0 - p.y / u_res.y * 2.0) * u_flip, 0.0, 1.0);\n"
	"	v_uv = a_uv;\n"
	"	v_pos = a_pos;\n"
	"}\n";

/* Shared by the fragment shaders. corner_cov: how much of the pixel at p is inside a rectangle `box` (x, y, w, h) with
   the corner radii `rad` (top left, top right, bottom right, bottom left): 1 inside, 0 outside, smooth over one pixel at
   the round corners (the same as draw.c's corner_alpha: the radius minus the distance of the pixel's middle from the
   corner circle's centre, plus a half). */
#define GPU_FS_COMMON \
	"precision highp float;\n" \
	"varying vec2 v_uv;\n" \
	"varying vec2 v_pos;\n" \
	"float corner_cov(vec2 p, vec4 box, vec4 rad) {\n" \
	"	vec2 q = p - box.xy;\n" \
	"	bool isl = q.x < box.z * 0.5;\n" \
	"	bool ist = q.y < box.w * 0.5;\n" \
	"	float R = ist ? (isl ? rad.x : rad.y) : (isl ? rad.w : rad.z);\n" \
	"	if (R <= 0.0) return 1.0;\n" \
	"	bool inx = isl ? q.x < R : q.x > box.z - R;\n" \
	"	bool iny = ist ? q.y < R : q.y > box.w - R;\n" \
	"	if (!(inx && iny)) return 1.0;\n" \
	"	vec2 c = vec2(isl ? R : box.z - R, ist ? R : box.w - R);\n" \
	"	return clamp(R - length(q - c) + 0.5, 0.0, 1.0);\n" \
	"}\n"

/* A picture. u_mode: 0 opaque (alpha byte ignored), 1 straight alpha, 2 premultiplied alpha. u_alpha fades everything.
   u_swap: 0 for a picture uploaded from memory (B, G, R, A), 1 for one the GPU drew (R, G, B, A). u_box and u_rad: when
   u_box.z > 0 the picture is cut to that rounded rectangle (a window's picture has round bottom corners). */
static const char gpu_fs_tex_src[] =
	GPU_FS_COMMON
	"uniform sampler2D u_tex;\n"
	"uniform float u_mode;\n"
	"uniform float u_alpha;\n"
	"uniform float u_swap;\n"
	"uniform vec4 u_box;\n"
	"uniform vec4 u_rad;\n"
	"void main() {\n"
	"	vec4 c = texture2D(u_tex, v_uv);\n"
	"	if (u_swap < 0.5) c = c.bgra;\n"
	"	vec4 o;\n"
	"	if (u_mode < 0.5) o = vec4(c.rgb, 1.0);\n"
	"	else if (u_mode < 1.5) o = vec4(c.rgb * c.a, c.a);\n"
	"	else o = c;\n"
	"	if (u_box.z > 0.0) o *= corner_cov(v_pos, u_box, u_rad);\n"
	"	gl_FragColor = o * u_alpha;\n"
	"}\n";

/* Full-resolution built-in wallpaper: look up the exact RGB value of the two-byte index. */
static const char gpu_fs_wallpaper_src[] =
	"precision highp float;\n"
	"varying vec2 v_uv;\n"
	"uniform highp sampler2D u_tex;\n"
	"uniform highp sampler2D u_palette;\n"
	"uniform float u_h;\n"
	"void main() {\n"
	"	vec2 i = floor(texture2D(u_tex, v_uv).rg * 255.0 + 0.5);\n"
	"	vec2 uv = (i + 0.5) / vec2(256.0, u_h);\n"
	"	gl_FragColor = vec4(texture2D(u_palette, uv).bgr, 1.0);\n"
	"}\n";

/* A rectangle of one colour with rounded corners (all radii 0: a plain rectangle). u_color is straight (not premultiplied). */
static const char gpu_fs_rrect_src[] =
	GPU_FS_COMMON
	"uniform vec4 u_box;\n"
	"uniform vec4 u_rad;\n"
	"uniform vec4 u_color;\n"
	"void main() {\n"
	"	float c = corner_cov(v_pos, u_box, u_rad);\n"
	"	gl_FragColor = vec4(u_color.rgb * u_color.a, u_color.a) * c;\n"
	"}\n";

/* A soft shadow round the box: half of the colour at its edge, nothing u_h away from it. */
static const char gpu_fs_shadow_src[] =
	GPU_FS_COMMON
	"uniform vec4 u_box;\n"
	"uniform vec4 u_rad;\n"
	"uniform vec4 u_color;\n"
	"uniform float u_h;\n"
	"void main() {\n"
	"	vec2 hs = u_box.zw * 0.5;\n"
	"	vec2 q = abs(v_pos - u_box.xy - hs) - hs + vec2(u_rad.x);\n"
	"	float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - u_rad.x;\n"
	"	float t = clamp(0.5 - d / u_h * 0.5, 0.0, 1.0);\n"
	"	t = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);\n"
	"	gl_FragColor = vec4(u_color.rgb * u_color.a, u_color.a) * t;\n"
	"}\n";

/* A line u_h wide just inside the box's edge, brightest at the top. */
static const char gpu_fs_rim_src[] =
	GPU_FS_COMMON
	"uniform vec4 u_box;\n"
	"uniform vec4 u_rad;\n"
	"uniform vec4 u_color;\n"
	"uniform float u_h;\n"
	"void main() {\n"
	"	vec2 hs = u_box.zw * 0.5;\n"
	"	vec2 q = abs(v_pos - u_box.xy - hs) - hs + vec2(u_rad.x);\n"
	"	float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - u_rad.x;\n"
	"	float c = clamp(0.5 - d, 0.0, 1.0) - clamp(0.5 - d - u_h, 0.0, 1.0);\n"
	"	c *= 1.0 - 0.55 * clamp((v_pos.y - u_box.y) / u_box.w, 0.0, 1.0);\n"
	"	gl_FragColor = vec4(u_color.rgb * u_color.a, u_color.a) * c;\n"
	"}\n";

/* A smooth line: u_seg is (x0, y0, x1, y1), u_h the half thickness plus a half pixel (draw.c's draw_line_aa). */
static const char gpu_fs_line_src[] =
	GPU_FS_COMMON
	"uniform vec4 u_seg;\n"
	"uniform float u_h;\n"
	"uniform vec4 u_color;\n"
	"void main() {\n"
	"	vec2 a = u_seg.xy;\n"
	"	vec2 ba = u_seg.zw - a;\n"
	"	vec2 pa = v_pos - a;\n"
	"	float len2 = dot(ba, ba);\n"
	"	float t = len2 > 0.0 ? clamp(dot(pa, ba) / len2, 0.0, 1.0) : 0.0;\n"
	"	float c = clamp(u_h - length(pa - ba * t), 0.0, 1.0);\n"
	"	gl_FragColor = vec4(u_color.rgb * u_color.a, u_color.a) * c;\n"
	"}\n";

/* Letters: the atlas holds one coverage value per pixel (GL_ALPHA); u_color is the letters' colour; nothing is drawn outside
   u_clip (x, y, w, h). */
static const char gpu_fs_text_src[] =
	GPU_FS_COMMON
	"uniform sampler2D u_tex;\n"
	"uniform vec4 u_color;\n"
	"uniform vec4 u_clip;\n"
	"void main() {\n"
	"	if (v_pos.x < u_clip.x || v_pos.y < u_clip.y || v_pos.x > u_clip.x + u_clip.z || v_pos.y > u_clip.y + u_clip.w) discard;\n"
	"	float c = texture2D(u_tex, v_uv).a * u_color.a;\n"
	"	gl_FragColor = vec4(u_color.rgb * c, c);\n"
	"}\n";

#endif
