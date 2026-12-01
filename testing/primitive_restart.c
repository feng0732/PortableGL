// Primitive restart: GL_PRIMITIVE_RESTART splits an indexed draw into
// independent primitive sequences at the restart index.  Each scene is
// drawn twice, once as a single indexed draw with restart markers and
// once as separate draws of the individual sequences.  The framebuffers
// must be identical, including facing/culling and flat (provoking
// vertex) attributes.  The restart values used (0xFF, 0xFFFF,
// 0xFFFFFFFF) are way past the end of the tiny vertex buffers, so any
// vertex read of a restart marker would blow up.

#include <stdlib.h>
#include <string.h>

static void prim_restart_vs(float* vs_output, vec4* vertex_attribs, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	builtins->gl_Position.x = vertex_attribs[PGL_ATTR_VERT].x;
	builtins->gl_Position.y = vertex_attribs[PGL_ATTR_VERT].y;
	builtins->gl_Position.z = 0.0f;
	builtins->gl_Position.w = 1.0f;
	((vec4*)vs_output)[0] = vertex_attribs[PGL_ATTR_COLOR];
}

// offset each instance horizontally so instancing is visible
static void prim_restart_inst_vs(float* vs_output, vec4* vertex_attribs, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	builtins->gl_Position.x = vertex_attribs[PGL_ATTR_VERT].x + 0.6f*(float)builtins->gl_InstanceID - 0.3f;
	builtins->gl_Position.y = vertex_attribs[PGL_ATTR_VERT].y;
	builtins->gl_Position.z = 0.0f;
	builtins->gl_Position.w = 1.0f;
	((vec4*)vs_output)[0] = vertex_attribs[PGL_ATTR_COLOR];
}

static void prim_restart_fs(float* fs_input, Shader_Builtins* builtins, void* uniforms)
{
	PGL_UNUSED(uniforms);
	builtins->gl_FragColor = ((vec4*)fs_input)[0];
}

static pix_t* fb_snap(void)
{
	pix_t* s = (pix_t*)malloc(WIDTH * HEIGHT * sizeof(pix_t));
	memcpy(s, the_Context.back_buffer.buf, WIDTH * HEIGHT * sizeof(pix_t));
	return s;
}

static int fb_equal(pix_t* s)
{
	return memcmp(s, the_Context.back_buffer.buf, WIDTH * HEIGHT * sizeof(pix_t)) == 0;
}

// guards against a vacuous pass when both draws came out empty
static int fb_nonblack(void)
{
	pix_t* p = (pix_t*)the_Context.back_buffer.buf;
	int n = 0;
	for (int i = 0; i < WIDTH * HEIGHT; ++i) {
		Color c = PIXEL_TO_COLOR(p[i]);
		if (c.r || c.g || c.b)
			++n;
	}
	return n;
}

static GLuint prim_restart_prog(vert_func vs)
{
	GLenum interp[] = { PGL_FLAT4 };
	GLuint prog = pglCreateProgram(vs, prim_restart_fs, 4, interp, GL_FALSE);
	glUseProgram(prog);
	return prog;
}

static void prim_restart_attribs(void)
{
	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glEnableVertexAttribArray(PGL_ATTR_COLOR);
	pglVertexAttribPointer(PGL_ATTR_VERT, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 6, 0);
	pglVertexAttribPointer(PGL_ATTR_COLOR, 4, GL_FLOAT, GL_FALSE, sizeof(float) * 6, (void*)(sizeof(float) * 2));
}

// x, y, r, g, b, a.  Distinct colors per vertex so the provoking vertex shows.
static float strip_verts[] = {
	-0.85f,  0.15f,  1, 0, 0, 1,
	-0.15f,  0.15f,  0, 1, 0, 1,
	-0.85f,  0.85f,  0, 0, 1, 1,
	-0.15f,  0.85f,  1, 1, 0, 1,
	 0.15f, -0.85f,  1, 0, 1, 1,
	 0.85f, -0.85f,  0, 1, 1, 1,
	 0.15f, -0.15f,  1, 1, 1, 1,
	 0.85f, -0.15f,  0.5f, 0.5f, 0.5f, 1
};

// Triangle strip, culling on, both provoking vertex conventions.
static void prim_restart_strip(void)
{
	GLuint indices[] = { 0, 1, 2, 3, 0xFFFFFFFFu, 4, 5, 6, 7 };
	GLuint prog, vbo, ebo;
	pix_t* snap;

	prog = prim_restart_prog(prim_restart_vs);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(strip_verts), strip_verts, GL_STATIC_DRAW);
	prim_restart_attribs();
	glGenBuffers(1, &ebo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

	glEnable(GL_CULL_FACE);
	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(0xFFFFFFFFu);

	{
		GLuint ri = 0;
		GLboolean en = GL_FALSE;
		glGetIntegerv(GL_PRIMITIVE_RESTART_INDEX, (GLint*)&ri);
		glGetBooleanv(GL_PRIMITIVE_RESTART, &en);
		PGL_EXPECT(ri == 0xFFFFFFFFu, "GL_PRIMITIVE_RESTART_INDEX get");
		PGL_EXPECT(en == GL_TRUE, "glGetBooleanv GL_PRIMITIVE_RESTART");
		PGL_EXPECT(glIsEnabled(GL_PRIMITIVE_RESTART) == GL_TRUE, "glIsEnabled GL_PRIMITIVE_RESTART");
	}

	for (int conv = 0; conv < 2; ++conv) {
		glProvokingVertex(conv ? GL_FIRST_VERTEX_CONVENTION : GL_LAST_VERTEX_CONVENTION);

		glClear(GL_COLOR_BUFFER_BIT);
		glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, 0);
		PGL_EXPECT(fb_nonblack() > 0, "strip restart drew pixels");
		snap = fb_snap();

		glClear(GL_COLOR_BUFFER_BIT);
		glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, 0);
		glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, (GLvoid*)(5 * sizeof(GLuint)));
		PGL_EXPECT(fb_equal(snap), conv ? "strip restart == separate draws (FIRST)"
		                                : "strip restart == separate draws (LAST)");
		free(snap);
	}

	glDeleteBuffers(1, &vbo);
	glDeleteBuffers(1, &ebo);
	glDeleteProgram(prog);
}

// Triangle fan from a client index array, ubyte indices.
static void prim_restart_fan(void)
{
	float verts[] = {
		// fan 1: center then perimeter
		-0.55f,  0.35f,  1, 0, 0, 1,
		-0.90f,  0.10f,  0, 1, 0, 1,
		-0.75f,  0.75f,  0, 0, 1, 1,
		-0.35f,  0.75f,  1, 1, 0, 1,
		-0.20f,  0.10f,  1, 0, 1, 1,
		// fan 2: center then perimeter
		 0.55f, -0.35f,  0, 1, 1, 1,
		 0.20f, -0.10f,  1, 1, 0, 1,
		 0.35f, -0.75f,  0, 0, 1, 1,
		 0.75f, -0.75f,  1, 0, 0, 1,
		 0.90f, -0.10f,  0, 1, 0, 1
	};
	GLubyte indices[] = { 0, 1, 2, 3, 4, 0xFF, 5, 6, 7, 8, 9 };
	GLuint prog, vbo;
	pix_t* snap;

	prog = prim_restart_prog(prim_restart_vs);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
	prim_restart_attribs();

	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(0xFF);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_FAN, 11, GL_UNSIGNED_BYTE, indices);
	PGL_EXPECT(fb_nonblack() > 0, "fan restart drew pixels");
	snap = fb_snap();

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_FAN, 5, GL_UNSIGNED_BYTE, indices);
	glDrawElements(GL_TRIANGLE_FAN, 5, GL_UNSIGNED_BYTE, indices + 6);
	PGL_EXPECT(fb_equal(snap), "fan restart == separate draws");
	free(snap);

	glDeleteBuffers(1, &vbo);
	glDeleteProgram(prog);
}

// Line strip and line loop, ushort indices.  The loop must close per
// sequence, not across the restart.
static void prim_restart_lines(void)
{
	float strip_v[] = {
		-0.90f,  0.80f,  1, 0, 0, 1,
		-0.60f,  0.50f,  0, 1, 0, 1,
		-0.30f,  0.80f,  0, 0, 1, 1,
		 0.00f,  0.50f,  1, 1, 0, 1,
		-0.90f,  0.20f,  1, 0, 1, 1,
		-0.50f, -0.10f,  0, 1, 1, 1,
		-0.10f,  0.20f,  1, 1, 1, 1
	};
	GLushort strip_idx[] = { 0, 1, 2, 3, 0xFFFF, 4, 5, 6 };
	float loop_v[] = {
		 0.20f,  0.60f,  1, 0, 0, 1,
		 0.50f,  0.90f,  0, 1, 0, 1,
		 0.80f,  0.60f,  0, 0, 1, 1,
		 0.20f, -0.30f,  1, 1, 0, 1,
		 0.50f,  0.00f,  1, 0, 1, 1,
		 0.80f, -0.30f,  0, 1, 1, 1
	};
	GLushort loop_idx[] = { 0, 1, 2, 0xFFFF, 3, 4, 5 };
	GLuint prog, vbo, ebo;
	pix_t* snap;

	prog = prim_restart_prog(prim_restart_vs);
	glGenBuffers(1, &vbo);
	glGenBuffers(1, &ebo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);

	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(0xFFFF);

	// strip
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(strip_v), strip_v, GL_STATIC_DRAW);
	prim_restart_attribs();
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(strip_idx), strip_idx, GL_STATIC_DRAW);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_LINE_STRIP, 8, GL_UNSIGNED_SHORT, 0);
	PGL_EXPECT(fb_nonblack() > 0, "line strip restart drew pixels");
	snap = fb_snap();

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_LINE_STRIP, 4, GL_UNSIGNED_SHORT, 0);
	glDrawElements(GL_LINE_STRIP, 3, GL_UNSIGNED_SHORT, (GLvoid*)(5 * sizeof(GLushort)));
	PGL_EXPECT(fb_equal(snap), "line strip restart == separate draws");
	free(snap);

	// loop
	glBufferData(GL_ARRAY_BUFFER, sizeof(loop_v), loop_v, GL_STATIC_DRAW);
	prim_restart_attribs();
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(loop_idx), loop_idx, GL_STATIC_DRAW);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_LINE_LOOP, 7, GL_UNSIGNED_SHORT, 0);
	PGL_EXPECT(fb_nonblack() > 0, "line loop restart drew pixels");
	snap = fb_snap();

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_SHORT, 0);
	glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_SHORT, (GLvoid*)(4 * sizeof(GLushort)));
	PGL_EXPECT(fb_equal(snap), "line loop restart == separate draws");
	free(snap);

	glDeleteBuffers(1, &vbo);
	glDeleteBuffers(1, &ebo);
	glDeleteProgram(prog);
}

// Instanced draw with ubyte indices through the BaseInstance entry point.
static void prim_restart_instanced(void)
{
	float verts[] = {
		-0.2f,  0.2f,  1, 0, 0, 1,
		 0.2f,  0.2f,  0, 1, 0, 1,
		-0.2f,  0.6f,  0, 0, 1, 1,
		 0.2f,  0.6f,  1, 1, 0, 1,
		-0.2f, -0.6f,  1, 0, 1, 1,
		 0.2f, -0.6f,  0, 1, 1, 1,
		-0.2f, -0.2f,  1, 1, 1, 1,
		 0.2f, -0.2f,  0.5f, 0.5f, 0.5f, 1
	};
	GLubyte indices[] = { 0, 1, 2, 3, 0xFF, 4, 5, 6, 7 };
	GLuint prog, vbo, ebo;
	pix_t* snap;

	prog = prim_restart_prog(prim_restart_inst_vs);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
	prim_restart_attribs();
	glGenBuffers(1, &ebo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(0xFF);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElementsInstancedBaseInstance(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_BYTE, 0, 2, 0);
	PGL_EXPECT(fb_nonblack() > 0, "instanced restart drew pixels");
	snap = fb_snap();

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElementsInstancedBaseInstance(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_BYTE, 0, 2, 0);
	glDrawElementsInstancedBaseInstance(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_BYTE, (GLvoid*)5, 2, 0);
	PGL_EXPECT(fb_equal(snap), "instanced restart == separate instanced draws");
	free(snap);

	glDeleteBuffers(1, &vbo);
	glDeleteBuffers(1, &ebo);
	glDeleteProgram(prog);
}

// 9000-index strip: restarts around the PGL_CHUNK_PRIMS (4096) batching
// boundary and one sequence long enough to span multiple chunks.
static void prim_restart_chunk(void)
{
	static GLuint indices[9000];
	float verts[16 * 6];
	GLuint prog, vbo, ebo;
	pix_t* snap;

	for (int i = 0; i < 16; ++i) {
		verts[i * 6 + 0] = -0.8f + (i % 4) * 0.5f;
		verts[i * 6 + 1] = -0.8f + (i / 4) * 0.5f;
		verts[i * 6 + 2] = (i & 1) ? 1.0f : 0.0f;
		verts[i * 6 + 3] = (i & 2) ? 1.0f : 0.0f;
		verts[i * 6 + 4] = (i & 4) ? 1.0f : 0.0f;
		verts[i * 6 + 5] = 1.0f;
	}
	for (int i = 0; i < 9000; ++i)
		indices[i] = i % 16;
	indices[100] = 0xFFFFFFFFu;
	indices[4095] = 0xFFFFFFFFu;
	indices[8600] = 0xFFFFFFFFu;

	prog = prim_restart_prog(prim_restart_vs);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
	prim_restart_attribs();
	glGenBuffers(1, &ebo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(0xFFFFFFFFu);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 9000, GL_UNSIGNED_INT, 0);
	PGL_EXPECT(fb_nonblack() > 0, "chunk restart drew pixels");
	snap = fb_snap();

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 100, GL_UNSIGNED_INT, 0);
	glDrawElements(GL_TRIANGLE_STRIP, 4095 - 101, GL_UNSIGNED_INT, (GLvoid*)(101 * sizeof(GLuint)));
	glDrawElements(GL_TRIANGLE_STRIP, 8600 - 4096, GL_UNSIGNED_INT, (GLvoid*)(4096 * sizeof(GLuint)));
	glDrawElements(GL_TRIANGLE_STRIP, 9000 - 8601, GL_UNSIGNED_INT, (GLvoid*)(8601 * sizeof(GLuint)));
	PGL_EXPECT(fb_equal(snap), "chunked restart == separate draws");
	free(snap);

	glDeleteBuffers(1, &vbo);
	glDeleteBuffers(1, &ebo);
	glDeleteProgram(prog);
}

// Disabled: the restart index is an ordinary vertex and changing
// glPrimitiveRestartIndex has no effect.
static void prim_restart_disabled(void)
{
	GLuint indices[] = { 0, 1, 2, 3, 2, 4, 5, 6, 7 };
	GLuint prog, vbo, ebo;
	pix_t* snap;
	pix_t* snap2;

	prog = prim_restart_prog(prim_restart_vs);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(strip_verts), strip_verts, GL_STATIC_DRAW);
	prim_restart_attribs();
	glGenBuffers(1, &ebo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

	PGL_EXPECT(glIsEnabled(GL_PRIMITIVE_RESTART) == GL_FALSE, "restart disabled by default");

	glPrimitiveRestartIndex(2);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, 0);
	PGL_EXPECT(fb_nonblack() > 0, "disabled restart drew pixels");
	snap = fb_snap();

	// a different restart index must not change anything while disabled
	glPrimitiveRestartIndex(0);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, 0);
	PGL_EXPECT(fb_equal(snap), "restart index ignored while disabled");

	// enabling must change the result (sanity that the marker splits)
	glEnable(GL_PRIMITIVE_RESTART);
	glPrimitiveRestartIndex(2);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, 0);
	PGL_EXPECT(!fb_equal(snap), "enabled restart changes the draw");
	free(snap);
	snap2 = fb_snap();

	// segments [0,1] and [3] form no triangles, only [4,5,6,7] remains
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, (GLvoid*)(5 * sizeof(GLuint)));
	PGL_EXPECT(fb_equal(snap2), "enabled restart == remaining segment");
	free(snap2);

	glDeleteBuffers(1, &vbo);
	glDeleteBuffers(1, &ebo);
	glDeleteProgram(prog);
}

void primitive_restart(int argc, char** argv, void* data)
{
	PGL_UNUSED(argv);
	PGL_UNUSED(data);

	switch (argc) {
	case 0: prim_restart_strip(); break;
	case 1: prim_restart_fan(); break;
	case 2: prim_restart_lines(); break;
	case 3: prim_restart_instanced(); break;
	case 4: prim_restart_chunk(); break;
	case 5: prim_restart_disabled(); break;
	}
}
