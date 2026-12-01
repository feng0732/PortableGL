// Standalone verification for per-fragment quad derivative automatic LOD.
//
// Build/run (from testing/):
//   gcc -std=c99 -O1 -I.. -o .task_test_mipmap_quad test_mipmap_quad.c -lm
//   ./.task_test_mipmap_quad
//   # with sanitizers:
//   gcc -std=c99 -g -O1 -fsanitize=address,undefined -I.. \
//       -o .task_test_mipmap_quad_asan test_mipmap_quad.c -lm && \
//   ASAN_OPTIONS=detect_leaks=0 ./.task_test_mipmap_quad_asan
//
// It checks, end to end through the public C-shader API:
//   1. Perspective ground: per-fragment LOD varies along screen rows
//      (near -> L0 red, far -> high mip blue) inside ONE triangle pair.
//      The UV varying is placed at vs_output slots 4-5 behind a fast dummy
//      pair at slots 0-3, so the old "first non-FLAT pair" convention scan
//      would pick the dummy and force a wrong (high) LOD everywhere.
//   2. Coordinate transforms done inside the fragment shader (UV * scale)
//      are reflected in the auto LOD.
//   3. Different texture samples in one fragment keep independent LOD state
//      (two calls with different rates/palettes -> 50% blend is the exact
//      combination of their own levels; a shared/leaked LOD would turn it
//      teal or gray).
//   4. Explicit texture2DLod / texture2DGrad keep their caller-given meaning
//      outside a draw (phase IDLE legacy/direct path).

#define PORTABLEGL_IMPLEMENTATION
#include "portablegl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define W 256
#define H 256

static int failures = 0;

#define CHECK(cond, msg) do { \
	if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); failures++; } \
	else { printf("ok: %s\n", msg); } \
} while (0)

static Color read_px(glContext* ctx, int x, int y)
{
	pix_t* p = &((pix_t*)ctx->back_buffer.lastrow)[-y * ctx->back_buffer.w + x];
	return PIXEL_TO_COLOR(*p);
}

static int color_near(Color c, int r, int g, int b, int tol)
{
	return abs((int)c.r - r) <= tol &&
	       abs((int)c.g - g) <= tol &&
	       abs((int)c.b - b) <= tol;
}

static GLuint make_solid_chain(const Color pal[4])
{
	GLuint tex;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

	int dims[4] = { 8, 4, 2, 1 };
	for (int l = 0; l < 4; ++l) {
		int n = dims[l] * dims[l];
		Color* buf = (Color*)malloc((size_t)n * sizeof(Color));
		for (int i = 0; i < n; ++i)
			buf[i] = pal[l];
		glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA, dims[l], dims[l], 0,
		             GL_RGBA, GL_UNSIGNED_BYTE, buf);
		free(buf);
	}
	return tex;
}

static void clear_gray(glContext* ctx)
{
	PGL_UNUSED(ctx);
	glClearColor(0.12f, 0.12f, 0.12f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
}

// --- Scenario 1: perspective ground, UV at vs_output slots 4-5 -------------

typedef struct { GLuint tex; } ground_u;

// Attribute 0 = vec4 clip homogeneous position; attribute 3 (TEXCOORD0) = vec2 UV.
// vs_output: [0..3] fast dummy pair (poisons the old convention scan),
//            [4..5] the real ground UV.
static void ground_vs(float* vs_output, vec4* va, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	vec2 uv = *(vec2*)&va[PGL_ATTR_TEXCOORD0];

	vec4* out4 = (vec4*)vs_output;
	out4[0] = make_v4(uv.x * 50.0f + 3.0f, uv.y * 50.0f, 0.0f, 1.0f);
	((vec2*)vs_output)[2] = uv; // slots 4,5

	builtins->gl_Position = va[PGL_ATTR_VERT];
}

static void ground_fs(float* fs_input, Shader_Builtins* builtins, void* uniforms)
{
	ground_u* u = (ground_u*)uniforms;
	float su = fs_input[4];
	float sv = fs_input[5];
	builtins->gl_FragColor = texture2D(u->tex, su, sv);
}

// Strip order: far-left(C), near-left(A), far-right(D), near-right(B).
// Pinhole ground: ndc_y = -K/Z with K=1.8; clip = ndc*w with w = Z.
static void draw_ground(GLuint tex)
{
	float pos[4 * 4] = {
		// C far-left  X=-1.6 Z=12 -> ndc(-0.1333,-0.15) w=12
		-1.6f, -1.8f, 0.0f, 12.0f,
		// A near-left  X=-1.6 Z=2  -> ndc(-0.8,-0.9)     w=2
		-1.6f, -1.8f, 0.0f,  2.0f,
		// D far-right  X=+1.6 Z=12 -> ndc( 0.1333,-0.15) w=12
		 1.6f, -1.8f, 0.0f, 12.0f,
		// B near-right X=+1.6 Z=2  -> ndc( 0.8,-0.9)     w=2
		 1.6f, -1.8f, 0.0f,  2.0f,
	};
	float uv[4 * 2] = {
		-0.4f, 12.0f,  // C: u=X*0.25, v=Z*1.0 (Z=12)
		-0.4f,  2.0f,  // A: Z=2
		 0.4f, 12.0f,  // D
		 0.4f,  2.0f,  // B
	};

	GLuint vbo_p, vbo_uv;
	glGenBuffers(1, &vbo_p);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_p);
	glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glVertexAttribPointer(PGL_ATTR_VERT, 4, GL_FLOAT, GL_FALSE, 0, 0);

	glGenBuffers(1, &vbo_uv);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_uv);
	glBufferData(GL_ARRAY_BUFFER, sizeof(uv), uv, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_TEXCOORD0);
	glVertexAttribPointer(PGL_ATTR_TEXCOORD0, 2, GL_FLOAT, GL_FALSE, 0, 0);

	GLenum interp[6] = { PGL_SMOOTH, PGL_SMOOTH, PGL_SMOOTH, PGL_SMOOTH,
	                     PGL_SMOOTH, PGL_SMOOTH };
	GLuint prog = pglCreateProgram(ground_vs, ground_fs, 6, interp, GL_FALSE);
	glUseProgram(prog);
	ground_u u = { tex };
	pglSetUniform(&u);

	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	glDeleteBuffers(1, &vbo_p);
	glDeleteBuffers(1, &vbo_uv);
}

static void scenario_ground(glContext* ctx, GLuint tex)
{
	printf("\n[1] perspective ground (per-fragment LOD, UV at slots 4-5)\n");
	clear_gray(ctx);
	draw_ground(tex);

	// Diagnostic column at x=128 (GL bottom-origin rows).
	printf("    column x=128 (y: RGB):");
	for (int y = 12; y <= 112; y += 8) {
		Color c = read_px(ctx, 128, y);
		printf(" %d=(%3d,%3d,%3d)", y, c.r, c.g, c.b);
	}
	printf("\n");

	Color near1 = read_px(ctx, 128, 24);
	Color near2 = read_px(ctx, 120, 20);
	Color near3 = read_px(ctx, 136, 28);
	printf("    near samples: (128,24)=(%d,%d,%d) (120,20)=(%d,%d,%d) (136,28)=(%d,%d,%d)\n",
	       near1.r, near1.g, near1.b, near2.r, near2.g, near2.b,
	       near3.r, near3.g, near3.b);
	CHECK(color_near(near1, 255, 0, 0, 70), "near ground row -> L0 red (detail retained)");
	CHECK(color_near(near2, 255, 0, 0, 70), "near ground row (off-center) -> L0 red");
	CHECK(color_near(near3, 255, 0, 0, 70), "near ground row (off-center) -> L0 red");

	Color far1 = read_px(ctx, 128, 107);
	Color far2 = read_px(ctx, 124, 106);
	Color far3 = read_px(ctx, 132, 106);
	printf("    far samples:  (128,107)=(%d,%d,%d) (124,106)=(%d,%d,%d) (132,106)=(%d,%d,%d)\n",
	       far1.r, far1.g, far1.b, far2.r, far2.g, far2.b,
	       far3.r, far3.g, far3.b);
	CHECK(color_near(far1, 0, 0, 255, 70), "far ground row -> L2 blue (low-res mip)");
	CHECK(color_near(far2, 0, 0, 255, 70), "far ground row (off-center) -> L2 blue");
	CHECK(color_near(far3, 0, 0, 255, 70), "far ground row (off-center) -> L2 blue");
}

// --- Scenario 2: FS-side coordinate transform scale -------------------------

typedef struct { GLuint tex; float scale; } scale_u;

static void scale_vs(float* vs_output, vec4* va, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	((vec2*)vs_output)[0] = *(vec2*)&va[PGL_ATTR_TEXCOORD0];
	builtins->gl_Position = va[PGL_ATTR_VERT];
}

static void scale_fs(float* fs_input, Shader_Builtins* builtins, void* uniforms)
{
	scale_u* u = (scale_u*)uniforms;
	vec2 uv = ((vec2*)fs_input)[0];
	// The transform happens in the fragment shader; auto LOD must see it.
	builtins->gl_FragColor = texture2D(u->tex, uv.x * u->scale, uv.y * u->scale);
}

// 64x64 px quad centered at (128,128): NDC half-extent = 32*2/W = 0.25.
static void draw_center_quad_scaled(GLuint tex, float scale)
{
	float px[] = {
		-0.25f,  0.25f, 0.0f, 1.0f,
		-0.25f, -0.25f, 0.0f, 1.0f,
		 0.25f,  0.25f, 0.0f, 1.0f,
		 0.25f, -0.25f, 0.0f, 1.0f,
	};
	float uv[] = { 0,1, 0,0, 1,1, 1,0 };

	GLuint vbo_p, vbo_uv;
	glGenBuffers(1, &vbo_p);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_p);
	glBufferData(GL_ARRAY_BUFFER, sizeof(px), px, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glVertexAttribPointer(PGL_ATTR_VERT, 4, GL_FLOAT, GL_FALSE, 0, 0);

	glGenBuffers(1, &vbo_uv);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_uv);
	glBufferData(GL_ARRAY_BUFFER, sizeof(uv), uv, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_TEXCOORD0);
	glVertexAttribPointer(PGL_ATTR_TEXCOORD0, 2, GL_FLOAT, GL_FALSE, 0, 0);

	GLenum interp[2] = { PGL_SMOOTH, PGL_SMOOTH };
	GLuint prog = pglCreateProgram(scale_vs, scale_fs, 2, interp, GL_FALSE);
	glUseProgram(prog);
	scale_u u = { tex, scale };
	pglSetUniform(&u);

	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	glDeleteBuffers(1, &vbo_p);
	glDeleteBuffers(1, &vbo_uv);
}

static int quad_patch_matches(glContext* ctx, int er, int eg, int eb, int tol)
{
	int pts[][2] = { {110,110}, {146,110}, {110,146}, {146,146}, {128,128} };
	int ok = 0;
	for (unsigned i = 0; i < sizeof(pts) / sizeof(pts[0]); ++i) {
		Color c = read_px(ctx, pts[i][0], pts[i][1]);
		if (color_near(c, er, eg, eb, tol))
			++ok;
		else
			printf("    patch (%d,%d)=(%d,%d,%d) expected (%d,%d,%d)\n",
			       pts[i][0], pts[i][1], c.r, c.g, c.b, er, eg, eb);
	}
	return ok >= 4;
}

static void scenario_transform(glContext* ctx, GLuint tex)
{
	printf("\n[2] fragment-shader UV scale reflected in auto LOD\n");
	struct { float scale; int r,g,b; const char* name; } cases[] = {
		{ 1.0f,  255, 0,   0,   "scale 1  -> L0 red"    },
		{ 16.0f, 0,   255, 0,   "scale 16 -> L1 green"  },
		{ 64.0f, 255, 255, 255, "scale 64 -> L3 white"  },
	};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		clear_gray(ctx);
		draw_center_quad_scaled(tex, cases[i].scale);
		CHECK(quad_patch_matches(ctx, cases[i].r, cases[i].g, cases[i].b, 55),
		      cases[i].name);
	}
}

// --- Scenario 3: two independent samples in one fragment --------------------

typedef struct { GLuint texA, texB; float scaleA, scaleB; } multi_u;

static void multi_vs(float* vs_output, vec4* va, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	((vec2*)vs_output)[0] = *(vec2*)&va[PGL_ATTR_TEXCOORD0];
	builtins->gl_Position = va[PGL_ATTR_VERT];
}

static void multi_fs(float* fs_input, Shader_Builtins* builtins, void* uniforms)
{
	multi_u* u = (multi_u*)uniforms;
	vec2 uv = ((vec2*)fs_input)[0];
	vec4 a = texture2D(u->texA, uv.x * u->scaleA, uv.y * u->scaleA);
	vec4 b = texture2D(u->texB, uv.x * u->scaleB, uv.y * u->scaleB);
	builtins->gl_FragColor = make_v4(0.5f * a.x + 0.5f * b.x,
	                                 0.5f * a.y + 0.5f * b.y,
	                                 0.5f * a.z + 0.5f * b.z, 1.0f);
}

static void draw_fullscreen_multi(GLuint texA, GLuint texB)
{
	float px[] = {
		-1.f,  1.f, 0.f, 1.f,
		-1.f, -1.f, 0.f, 1.f,
		 1.f,  1.f, 0.f, 1.f,
		 1.f, -1.f, 0.f, 1.f,
	};
	float uv[] = { 0,1, 0,0, 1,1, 1,0 };

	GLuint vbo_p, vbo_uv;
	glGenBuffers(1, &vbo_p);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_p);
	glBufferData(GL_ARRAY_BUFFER, sizeof(px), px, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glVertexAttribPointer(PGL_ATTR_VERT, 4, GL_FLOAT, GL_FALSE, 0, 0);

	glGenBuffers(1, &vbo_uv);
	glBindBuffer(GL_ARRAY_BUFFER, vbo_uv);
	glBufferData(GL_ARRAY_BUFFER, sizeof(uv), uv, GL_STATIC_DRAW);
	glEnableVertexAttribArray(PGL_ATTR_TEXCOORD0);
	glVertexAttribPointer(PGL_ATTR_TEXCOORD0, 2, GL_FLOAT, GL_FALSE, 0, 0);

	GLenum interp[2] = { PGL_SMOOTH, PGL_SMOOTH };
	GLuint prog = pglCreateProgram(multi_vs, multi_fs, 2, interp, GL_FALSE);
	glUseProgram(prog);
	multi_u u = { texA, texB, 1.0f, 64.0f };
	pglSetUniform(&u);

	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	glDeleteBuffers(1, &vbo_p);
	glDeleteBuffers(1, &vbo_uv);
}

static void scenario_multi(glContext* ctx, GLuint texA, GLuint texB)
{
	printf("\n[3] two texture samples in one fragment keep separate LOD\n");
	clear_gray(ctx);
	draw_fullscreen_multi(texA, texB);

	// A: scale 1 on 256px full-screen UV -> rho ~= 8/256 -> L0 of texA = red.
	// B: scale 64 -> rho ~= 2 -> lambda ~= 1 -> L1 of texB = blue (alt palette).
	// 50/50 blend -> purple (~128,0,128). Leaked state would give teal/gray.
	int pts[][2] = { {64,64}, {192,64}, {64,192}, {192,192}, {128,128} };
	int ok = 0;
	for (unsigned i = 0; i < sizeof(pts) / sizeof(pts[0]); ++i) {
		Color c = read_px(ctx, pts[i][0], pts[i][1]);
		printf("    (%3d,%3d)=(%3d,%3d,%3d)\n", pts[i][0], pts[i][1], c.r, c.g, c.b);
		if (color_near(c, 128, 0, 128, 45))
			++ok;
	}
	CHECK(ok >= 4, "multi-sample blend is independent red+blue -> purple");
}

// --- Scenario 4: explicit Lod/Grad semantics unchanged ----------------------

static void scenario_explicit(GLuint tex)
{
	printf("\n[4] explicit Lod / Grad keep caller meaning (direct calls)\n");
	vec4 c;
	c = texture2DLod(tex, 0.5f, 0.5f, 2.0f);
	CHECK(fabsf(c.z - 1.0f) < 0.05f && c.x < 0.05f && c.y < 0.05f,
	      "texture2DLod(lod=2) -> L2 blue");

	c = texture2DLod(tex, 0.5f, 0.5f, 1.0f);
	CHECK(fabsf(c.y - 1.0f) < 0.05f && c.x < 0.05f && c.z < 0.05f,
	      "texture2DLod(lod=1) -> L1 green");

	c = texture2DGrad(tex, 0.5f, 0.5f, 0.5f, 0.f, 0.f, 0.f);
	CHECK(fabsf(c.z - 1.0f) < 0.05f && c.x < 0.05f && c.y < 0.05f,
	      "texture2DGrad(dUdx=0.5 -> rho=4 -> lambda=2) -> L2 blue");

	// Direct auto call outside any draw uses the idle/legacy path (no quad).
	c = texture2D(tex, 0.5f, 0.5f);
	CHECK(fabsf(c.x - 1.0f) < 0.05f && c.y < 0.05f && c.z < 0.05f,
	      "direct texture2D outside draw -> idle path -> L0 red");
}

int main(void)
{
	pix_t* bbuf = (pix_t*)calloc((size_t)W * H, sizeof(pix_t));
	if (!bbuf) {
		fprintf(stderr, "calloc back buffer failed\n");
		return 2;
	}
	glContext ctx;
	if (!init_glContext(&ctx, &bbuf, W, H)) {
		fprintf(stderr, "init_glContext failed\n");
		return 2;
	}
	set_glContext(&ctx);

	const Color pal_std[4] = {
		{ 255, 0,   0,   255 }, // L0 red
		{ 0,   255, 0,   255 }, // L1 green
		{ 0,   0,   255, 255 }, // L2 blue
		{ 255, 255, 255, 255 }, // L3 white
	};
	const Color pal_alt[4] = {
		{ 0,   255, 255, 255 }, // L0 cyan
		{ 0,   0,   255, 255 }, // L1 blue
		{ 255, 0,   255, 255 }, // L2 magenta
		{ 255, 255, 0,   255 }, // L3 yellow
	};

	GLuint tex = make_solid_chain(pal_std);
	GLuint texAlt = make_solid_chain(pal_alt);

	scenario_ground(&ctx, tex);
	scenario_transform(&ctx, tex);
	scenario_multi(&ctx, tex, texAlt);
	scenario_explicit(tex);

	glDeleteTextures(1, &tex);
	glDeleteTextures(1, &texAlt);
	free(bbuf);

	if (failures == 0) {
		printf("\nquad_lod_verify: ALL CHECKS PASSED\n");
		return 0;
	}
	printf("\nquad_lod_verify: %d CHECK(S) FAILED\n", failures);
	return 1;
}
