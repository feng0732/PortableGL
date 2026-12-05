// Runtime probe: trace one sRGB-encoded U8 texel through PortableGL's
// texture sample -> shader -> default FB / FBO attachment -> ReadPixels paths.
// Read-only experiment; does not modify library code.
#define PGL_EXCLUDE_STUBS
#define PORTABLEGL_IMPLEMENTATION
#include "portablegl.h"

#include <stdio.h>
#include <math.h>

#define W 16
#define H 16

static glContext ctx;
static pix_t* bbuf = NULL;

// --- shaders ----------------------------------------------------------------

static void ident_vs(float* vs_out, vec4* attribs, Shader_Builtins* b, void* u)
{
	(void)vs_out; (void)u;
	b->gl_Position = attribs[0];
}

// fullscreen triangle strip: pos (attr0), uv (attr1)
static void tex_vs(float* vs_out, vec4* attribs, Shader_Builtins* b, void* u)
{
	(void)u;
	b->gl_Position = attribs[0];
	((vec2*)vs_out)[0].x = attribs[1].x;
	((vec2*)vs_out)[0].y = attribs[1].y;
}

typedef struct { GLuint tex; } TexUni;

static void sample_fs(float* fs_in, Shader_Builtins* b, void* u)
{
	vec2 tc = ((vec2*)fs_in)[0];
	GLuint tex = ((TexUni*)u)->tex;
	b->gl_FragColor = texture2D(tex, tc.x, tc.y);
}

static float g_solid[4];
static void solid_fs(float* fs_in, Shader_Builtins* b, void* u)
{
	(void)fs_in; (void)u;
	b->gl_FragColor = make_v4(g_solid[0], g_solid[1], g_solid[2], g_solid[3]);
}

static const float quad_pts[] = {
	-1.f,  1.f, 0.f,
	-1.f, -1.f, 0.f,
	 1.f,  1.f, 0.f,
	 1.f, -1.f, 0.f,
};
static const float quad_uv[] = {
	0.f, 1.f,
	0.f, 0.f,
	1.f, 1.f,
	1.f, 0.f,
};

static void draw_fullscreen_tex(GLuint tex)
{
	GLenum interp[] = { PGL_SMOOTH, PGL_SMOOTH };
	GLuint prog = pglCreateProgram(tex_vs, sample_fs, 2, interp, GL_FALSE);
	glUseProgram(prog);
	TexUni uni = { tex };
	pglSetUniform(&uni);

	GLuint vbo[2];
	glGenBuffers(2, vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad_pts), quad_pts, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
	glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad_uv), quad_uv, GL_STATIC_DRAW);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDeleteBuffers(2, vbo);
	glDeleteProgram(prog);
}

static void draw_fullscreen_solid(float r, float g, float bl, float a)
{
	g_solid[0] = r; g_solid[1] = g; g_solid[2] = bl; g_solid[3] = a;
	GLuint prog = pglCreateProgram(ident_vs, solid_fs, 0, NULL, GL_FALSE);
	glUseProgram(prog);
	GLuint vbo;
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad_pts), quad_pts, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDeleteBuffers(1, &vbo);
	glDeleteProgram(prog);
}

static GLuint make_tex1x1(GLint ifmt, u8 r, u8 g, u8 b, u8 a)
{
	Color px = { r, g, b, a };
	GLuint tex;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, ifmt, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &px);
	return tex;
}

static GLuint make_empty_rgba8_tex(int w, int h)
{
	GLuint tex;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	return tex;
}

static void read_center_u8(const char* label)
{
	u8 px[4] = {0};
	glReadPixels(W/2, H/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("  %-28s ReadPixels U8 RGBA = (%3d, %3d, %3d, %3d)  normalized=(%.4f, %.4f, %.4f, %.4f)\n",
	       label, px[0], px[1], px[2], px[3],
	       px[0]/255.f, px[1]/255.f, px[2]/255.f, px[3]/255.f);
}

static void read_center_f32(const char* label)
{
	float f[4] = {0};
	glReadPixels(W/2, H/2, 1, 1, GL_RGBA, GL_FLOAT, f);
	printf("  %-28s ReadPixels F32 RGBA = (%.6f, %.6f, %.6f, %.6f)\n",
	       label, f[0], f[1], f[2], f[3]);
}

// reference sRGB transfer (same math as the PGL LUT)
static float srgb_decode(float cs)
{
	return (cs <= 0.04045f) ? cs / 12.92f : powf((cs + 0.055f) / 1.055f, 2.4f);
}
static float srgb_encode(float cl)
{
	if (cl <= 0.f) return 0.f;
	if (cl >= 1.f) return 1.f;
	return (cl <= 0.0031308f) ? 12.92f * cl : 1.055f * powf(cl, 1.f/2.4f) - 0.055f;
}

int main(void)
{
	if (!init_glContext(&ctx, &bbuf, W, H)) {
		puts("init failed"); return 1;
	}
	glViewport(0, 0, W, H);

	const u8 enc = 187;              // sRGB-encoded byte ~ mid gray
	const float cs = enc / 255.f;    // 0.7333 encoded
	const float lin = srgb_decode(cs);
	printf("Reference: encoded byte %d -> cs=%.6f -> linear=%.6f -> re-encode=%.6f (byte ~%d)\n",
	       enc, cs, lin, srgb_encode(lin), (int)(srgb_encode(lin)*255.f + 0.5f));
	printf("Naive identity (no color mgmt) byte would stay: %d (%.4f)\n\n", enc, cs);

	// ---- A. plain GL_RGBA texture (no sRGB flag): direct to default FB ----
	printf("A. GL_RGBA U8 texture, sample -> default framebuffer\n");
	GLuint t_plain = make_tex1x1(GL_RGBA, enc, enc, enc, 255);
	vec4 v = texture2D(t_plain, 0.5f, 0.5f);
	printf("  texture2D() shader return     = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);
	draw_fullscreen_tex(t_plain);
	read_center_u8("default FB");

	// ---- B. GL_SRGB_ALPHA texture: direct to default FB -------------------
	printf("\nB. GL_SRGB_ALPHA U8 texture, sample -> default framebuffer\n");
	GLuint t_srgb = make_tex1x1(GL_SRGB_ALPHA, enc, enc, enc, 255);
	v = texture2D(t_srgb, 0.5f, 0.5f);
	printf("  texture2D() shader return     = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);
	draw_fullscreen_tex(t_srgb);
	read_center_u8("default FB");

	// ---- C. sRGB texture -> FBO RGBA8 attachment -> sample that attachment
	printf("\nC. GL_SRGB_ALPHA texture -> FBO RGBA8 attachment, then sample & present\n");
	GLuint fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	GLuint att = make_empty_rgba8_tex(W, H);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, att, 0);
	GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	printf("  FBO status = 0x%x (COMPLETE=0x%x)\n", st, GL_FRAMEBUFFER_COMPLETE);
	draw_fullscreen_tex(t_srgb);
	read_center_u8("FBO RGBA8 (after draw)");
	// raw texture memory of the attachment via texelFetch (still flagged GL_RGBA)
	v = texelFetch2D(att, W/2, H/2, 0);
	printf("  texelFetch2D(attachment)      = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);

	// present the attachment onto the default FB, attachment sampled as plain data
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	draw_fullscreen_tex(att);
	read_center_u8("default FB (composite)");

	// ---- D. same attachment, but flag it sRGB then sample (double decode risk)
	printf("\nD. Same attachment bytes, pglSetTextureSRGB(TRUE) then sample -> default FB\n");
	pglSetTextureSRGB(att, GL_TRUE);
	v = texelFetch2D(att, W/2, H/2, 0);
	printf("  texelFetch2D after srgb flag  = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);
	draw_fullscreen_tex(att);
	read_center_u8("default FB (flagged sRGB)");
	pglSetTextureSRGB(att, GL_FALSE);

	// ---- E. blending in the FBO path: src-alpha over black ---------------
	printf("\nE. sRGB texture sampled to linear 0.5, blended SRC_ALPHA over black in FBO\n");
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glClearColor(0.f, 0.f, 0.f, 1.f);
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	// 50%% alpha version of the sRGB gray
	GLuint t_srgb_a = make_tex1x1(GL_SRGB_ALPHA, enc, enc, enc, 128);
	draw_fullscreen_tex(t_srgb_a);
	read_center_u8("FBO after alpha blend");
	float expect_lin = lin * (128.f/255.f); // dst black, Sa*src + (1-Sa)*0
	printf("  expected linear result        = %.6f -> naive store byte ~%d; sRGB-encoded byte would be ~%d\n",
	       expect_lin, (int)(expect_lin*255.f + 0.5f),
	       (int)(srgb_encode(expect_lin)*255.f + 0.5f));
	glDisable(GL_BLEND);

	// ---- F. float FBO attachment ------------------------------------------
	printf("\nF. sRGB texture -> FBO RGBA32F attachment\n");
	GLuint fbo_f;
	glGenFramebuffers(1, &fbo_f);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_f);
	GLuint attf;
	glGenTextures(1, &attf);
	glBindTexture(GL_TEXTURE_2D, attf);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	float finit[4] = { 0.f, 0.f, 0.f, 1.f };
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, W, H, 0, GL_RGBA, GL_FLOAT, finit);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, attf, 0);
	st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	printf("  FBO float status = 0x%x\n", st);
	draw_fullscreen_tex(t_srgb);
	read_center_f32("FBO RGBA32F (after draw)");
	v = texelFetch2D(attf, W/2, H/2, 0);
	printf("  texelFetch2D(float attach)    = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);

	// ---- G. mipmap path on sRGB texture -----------------------------------
	printf("\nG. glGenerateMipmap on GL_SRGB_ALPHA texture (linear box filter)\n");	Color mip_src[4] = { {0,0,0,255}, {255,255,255,255}, {255,255,255,255}, {0,0,0,255} };
	GLuint t_mip;
	glGenTextures(1, &t_mip);
	glBindTexture(GL_TEXTURE_2D, t_mip);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB_ALPHA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip_src);
	glGenerateMipmap(GL_TEXTURE_2D);
	v = texelFetch2D(t_mip, 0, 0, 1);
	printf("  L1 texel (avg of 0 & 255)     = (%.6f, %.6f, %.6f, %.6f)\n", v.x, v.y, v.z, v.w);
	printf("  linear avg decode(0)+decode(1)/2 = %.6f; encoded-space avg would be %.6f\n",
	       (srgb_decode(0.f) + srgb_decode(1.f)) / 2.f, 0.5f);

	// ---- H. LINEAR filter interpolation space -----------------------------
	printf("\nH. 1x2 sRGB texture (bytes 0 and 187), LINEAR at texel midpoint\n");
	Color h_src[2] = { {0,0,0,255}, {187,187,187,255} };
	GLuint t_h;
	glGenTextures(1, &t_h);
	glBindTexture(GL_TEXTURE_2D, t_h);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB_ALPHA, 1, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, h_src);
	v = texture2D(t_h, 0.5f, 0.5f); // boundary between the two texel rows
	printf("  sRGB LINEAR midpoint         = %.6f (linear-space avg = %.6f)\n",
	       v.x, (srgb_decode(0.f) + lin) / 2.f);
	GLuint t_h2;
	glGenTextures(1, &t_h2);
	glBindTexture(GL_TEXTURE_2D, t_h2);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, h_src);
	v = texture2D(t_h2, 0.5f, 0.5f);
	printf("  plain RGBA LINEAR midpoint   = %.6f (encoded-space avg = %.6f)\n",
	       v.x, (0.f + cs) / 2.f);

	// ---- I. glBlitFramebuffer between FBO and default FB ------------------
	printf("\nI. glBlitFramebuffer FBO RGBA8 -> default FB (LINEAR)\n");
	glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);   // holds 126-gray from case C/E flow
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
	glClearColor(0.1f, 0.1f, 0.1f, 1.f);
	glClear(GL_COLOR_BUFFER_BIT);
	glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
	read_center_u8("default FB after blit");

	free_glContext(&ctx);
	puts("\ndone");
	return 0;
}
