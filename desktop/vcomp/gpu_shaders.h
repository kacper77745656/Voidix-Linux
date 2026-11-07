/* The shaders of the GPU drawing path (OpenGL ES 2.0, GLSL ES 1.00). Kept in their own header so a small test program can
   compile them without the rest of vcomp.

   Pictures are 32 bits per pixel, in memory B, G, R, A (a 0xAARRGGBB value on a little-endian machine). They are given
   to OpenGL as GL_RGBA bytes, so the texture's r, g, b, a are B, G, R, A, and the fragment shader puts them back in
   order with .bgra. Drawing uses premultiplied alpha blending (GL_ONE, GL_ONE_MINUS_SRC_ALPHA). */
#ifndef VCOMP_GPU_SHADERS_H
#define VCOMP_GPU_SHADERS_H

/* Pixel coordinates in (y down), made into clip coordinates here. */
static const char gpu_vs_src[] =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_uv;\n"
	"uniform vec2 u_res;\n"
	"varying vec2 v_uv;\n"
	"void main() {\n"
	"	gl_Position = vec4(a_pos.x / u_res.x * 2.0 - 1.0, 1.0 - a_pos.y / u_res.y * 2.0, 0.0, 1.0);\n"
	"	v_uv = a_uv;\n"
	"}\n";

/* u_mode: 0 opaque (alpha byte ignored), 1 straight alpha, 2 premultiplied alpha. u_alpha fades everything. */
static const char gpu_fs_tex_src[] =
	"precision highp float;\n"
	"varying vec2 v_uv;\n"
	"uniform sampler2D u_tex;\n"
	"uniform float u_mode;\n"
	"uniform float u_alpha;\n"
	"void main() {\n"
	"	vec4 c = texture2D(u_tex, v_uv).bgra;\n"
	"	if (u_mode < 0.5) gl_FragColor = vec4(c.rgb, 1.0) * u_alpha;\n"
	"	else if (u_mode < 1.5) gl_FragColor = vec4(c.rgb * c.a, c.a) * u_alpha;\n"
	"	else gl_FragColor = c * u_alpha;\n"
	"}\n";

static const char gpu_fs_solid_src[] =
	"precision highp float;\n"
	"varying vec2 v_uv;\n"
	"uniform vec4 u_color;\n"
	"void main() {\n"
	"	gl_FragColor = vec4(u_color.rgb * u_color.a, u_color.a);\n"
	"}\n";

#endif
