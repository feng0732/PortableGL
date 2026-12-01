
// Dense flat grid at ~1 triangle per pixel, rotated so edges are not
// 45°/axis-aligned (those make line_func exactly 0 and the old sentinel
// already works). Same density as Iceland CPU terrain from the article
// camera. PGL_EXPECT fails on clear-color holes in a conservative interior.
void fill_watertight(int argc, char** argv, void* data)
{
	PGL_UNUSED(argc);
	PGL_UNUSED(argv);
	PGL_UNUSED(data);

	const int n = 256; /* quads on a side */
	const int nv = n + 1;
	const int nverts = nv * nv;
	const int nidx = n * n * 6;
	const float ang = 23.0f * 3.14159265f / 180.0f;
	const float ca = cosf(ang);
	const float sa = sinf(ang);

	float* verts = (float*)malloc((size_t)nverts * 3 * sizeof(float));
	GLuint* idx = (GLuint*)malloc((size_t)nidx * sizeof(GLuint));
	PGL_EXPECT(verts && idx, "grid alloc");
	if (!verts || !idx) {
		free(verts);
		free(idx);
		return;
	}

	/* NDC square [-0.5, 0.5], then rotate. ~1.25 px/quad at 640. */
	for (int j = 0; j < nv; ++j) {
		float v = (float)j / (float)n - 0.5f;
		for (int i = 0; i < nv; ++i) {
			float u = (float)i / (float)n - 0.5f;
			float* p = &verts[(j * nv + i) * 3];
			p[0] = ca * u - sa * v;
			p[1] = sa * u + ca * v;
			p[2] = 0.0f;
		}
	}

	int k = 0;
	for (int j = 0; j < n; ++j) {
		for (int i = 0; i < n; ++i) {
			GLuint a = (GLuint)(j * nv + i);
			GLuint b = a + 1;
			GLuint d = a + (GLuint)nv + 1;
			GLuint cidx = a + (GLuint)nv;
			idx[k++] = a;
			idx[k++] = b;
			idx[k++] = d;
			idx[k++] = a;
			idx[k++] = d;
			idx[k++] = cidx;
		}
	}

	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glVertexAttribPointer(PGL_ATTR_VERT, 3, GL_FLOAT, GL_FALSE, 0, verts);

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawElements(GL_TRIANGLES, nidx, GL_UNSIGNED_INT, idx);

	/* Inscribed disk of the unrotated square survives the rotation. */
	int cx = WIDTH / 2;
	int cy = HEIGHT / 2;
	int r2 = 120 * 120;
	int holes = 0;
	for (int y = cy - 120; y <= cy + 120; ++y) {
		for (int x = cx - 120; x <= cx + 120; ++x) {
			int dx = x - cx, dy = y - cy;
			if (dx * dx + dy * dy >= r2)
				continue;
			pix_t pix = ((pix_t*)the_Context.back_buffer.lastrow)[-y * WIDTH + x];
			Color col = PIXEL_TO_COLOR(pix);
			if (col.r == 0 && col.g == 0 && col.b == 0)
				holes++;
		}
	}
	char msg[96];
	snprintf(msg, sizeof(msg), "interior clear-color holes=%d", holes);
	PGL_EXPECT(holes == 0, msg);

	free(verts);
	free(idx);
}

// Integer edge equation of the snapped edge, mirrored from the rasterizer so
// the test scans exactly the samples the fill rule classifies as on-edge.
static long long fill_edge_eval(int ax, int ay, int bx, int by, int px, int py)
{
	return (long long)(ay - by) * px + (long long)(bx - ax) * py
	     + (long long)ax * by - (long long)bx * ay;
}

static int fill_snap(float v)
{
	return (int)floorf(v * 256.0f + 0.5f);
}

// Window -> NDC on a viewport of size vw x vh.
static float fill_ndcx(float wx, int vw) { return wx / (vw / 2.0f) - 1.0f; }
static float fill_ndcy(float wy, int vh) { return wy / (vh / 2.0f) - 1.0f; }

// Two triangles sharing edge A->B, drawn with either winding along the edge.
// swap != 0 reverses the shared-edge direction in both triangles.
static void fill_shared_edge_pair(float awx, float awy, float bwx, float bwy,
                                  float c1wx, float c1wy, float c2wx, float c2wy,
                                  int vw, int vh, int swap)
{
	float verts[18];
	if (!swap) {
		// T1 = A,B,C1 ; T2 = A,C2,B
		float tmp[] = {
			fill_ndcx(awx, vw), fill_ndcy(awy, vh), 0.0f,
			fill_ndcx(bwx, vw), fill_ndcy(bwy, vh), 0.0f,
			fill_ndcx(c1wx, vw), fill_ndcy(c1wy, vh), 0.0f,

			fill_ndcx(awx, vw), fill_ndcy(awy, vh), 0.0f,
			fill_ndcx(c2wx, vw), fill_ndcy(c2wy, vh), 0.0f,
			fill_ndcx(bwx, vw), fill_ndcy(bwy, vh), 0.0f,
		};
		memcpy(verts, tmp, sizeof(verts));
	} else {
		// Same two triangles, both shared-edge directions reversed.
		float tmp[] = {
			fill_ndcx(bwx, vw), fill_ndcy(bwy, vh), 0.0f,
			fill_ndcx(awx, vw), fill_ndcy(awy, vh), 0.0f,
			fill_ndcx(c1wx, vw), fill_ndcy(c1wy, vh), 0.0f,

			fill_ndcx(bwx, vw), fill_ndcy(bwy, vh), 0.0f,
			fill_ndcx(c2wx, vw), fill_ndcy(c2wy, vh), 0.0f,
			fill_ndcx(awx, vw), fill_ndcy(awy, vh), 0.0f,
		};
		memcpy(verts, tmp, sizeof(verts));
	}

	glEnableVertexAttribArray(PGL_ATTR_VERT);
	glVertexAttribPointer(PGL_ATTR_VERT, 3, GL_FLOAT, GL_FALSE, 0, verts);
	glDrawArrays(GL_TRIANGLES, 0, 6);
}

static void fill_clear(void)
{
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT
#ifndef PGL_NO_DEPTH_NO_STENCIL
# ifndef PGL_NO_STENCIL
	                       | GL_STENCIL_BUFFER_BIT
# endif
#endif
	);
}

#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
static void fill_stencil_incr(void)
{
	glEnable(GL_STENCIL_TEST);
	glStencilFunc(GL_ALWAYS, 0, 0xFF);
	glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
	glStencilMask(0xFF);
}
#endif

// Scan every pixel center exactly on the snapped edge A->B within the segment.
// Returns the number of samples, clear-color holes and (if stencil exists)
// samples whose coverage count is not exactly 1.
static void fill_scan_edge(int ax, int ay, int bx, int by,
                           int* on_edge, int* holes, int* overdraw)
{
	*on_edge = *holes = *overdraw = 0;
	for (int y = 0; y < HEIGHT; ++y) {
		for (int x = 0; x < WIDTH; ++x) {
			int px = (x << 8) + 128;
			int py = (y << 8) + 128;
			if (fill_edge_eval(ax, ay, bx, by, px, py) != 0)
				continue;
			if (px < ax || px > bx) /* outside the shared segment */
				continue;
			(*on_edge)++;

			pix_t pix = ((pix_t*)the_Context.back_buffer.lastrow)[-y * WIDTH + x];
			Color col = PIXEL_TO_COLOR(pix);
			if (col.r == 0 && col.g == 0 && col.b == 0)
				(*holes)++;
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
			/* lastrow convention: window (x,y) is index -y*WIDTH+x */
			unsigned s = (unsigned)GET_STENCIL(-y * WIDTH + x);
			if (s != 1)
				(*overdraw)++;
#endif
		}
	}
}

// Region invariant: in the conservative interior rectangle every covered
// sample is covered exactly once (stencil == 1). Stencil-only builds return
// 0. Black holes are reported separately.
static void fill_scan_region(int x0, int y0, int x1, int y1,
                             int* holes, int* overdraw)
{
	*holes = *overdraw = 0;
	for (int y = y0; y <= y1; ++y) {
		for (int x = x0; x <= x1; ++x) {
			pix_t pix = ((pix_t*)the_Context.back_buffer.lastrow)[-y * WIDTH + x];
			Color col = PIXEL_TO_COLOR(pix);
			if (col.r == 0 && col.g == 0 && col.b == 0)
				(*holes)++;
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
			unsigned s = (unsigned)GET_STENCIL(-y * WIDTH + x);
			if (s != 1)
				(*overdraw)++;
#endif
		}
	}
}

void fill_edge_ownership(int argc, char** argv, void* data)
{
	PGL_UNUSED(argc);
	PGL_UNUSED(argv);
	PGL_UNUSED(data);

	/* Window-space shared edge A(1,1.5)->B(201,401.5): after 1/256 snapping
	   it runs (-256,-640) + t*(128,256), i.e. straight through the old fixed
	   sentinel point. Odd-t lattice points are exact pixel centers. */
	const float awx = 1.0f, awy = 1.5f, bwx = 201.0f, bwy = 401.5f;

	int ax = fill_snap(awx), ay = fill_snap(awy);
	int bx = fill_snap(bwx), by = fill_snap(bwy);
	PGL_EXPECT(fill_edge_eval(ax, ay, bx, by, -256, -640) == 0,
	           "test edge must pass through the old sentinel point");

	char msg[128];

	/* ---- 1. Sentinel-collinear shared edge: no crack, coverage == 1 ---- */
	fill_clear();
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	fill_stencil_incr();
#endif
	fill_shared_edge_pair(awx, awy, bwx, bwy,
	                      450.0f, 20.0f, 20.0f, 480.0f,
	                      WIDTH, HEIGHT, 0);

	int on_edge = 0, holes = 0, overdraw = 0;
	fill_scan_edge(ax, ay, bx, by, &on_edge, &holes, &overdraw);
	snprintf(msg, sizeof(msg), "crack on sentinel-collinear edge: %d/%d",
	         holes, on_edge);
	PGL_EXPECT(holes == 0, msg);
	PGL_EXPECT(on_edge > 50, "edge must hit many exact pixel centers");
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	snprintf(msg, sizeof(msg), "shared edge coverage != 1 at %d samples", overdraw);
	PGL_EXPECT(overdraw == 0, msg);
	glDisable(GL_STENCIL_TEST);
#endif

	/* ---- 2. Reversing the winding must not change ownership/coverage ---- */
	fill_clear();
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	fill_stencil_incr();
#endif
	fill_shared_edge_pair(awx, awy, bwx, bwy,
	                      450.0f, 20.0f, 20.0f, 480.0f,
	                      WIDTH, HEIGHT, 1);
	int w_on = 0, w_holes = 0, w_over = 0;
	fill_scan_edge(ax, ay, bx, by, &w_on, &w_holes, &w_over);
	snprintf(msg, sizeof(msg), "crack with reversed winding: %d/%d",
	         w_holes, w_on);
	PGL_EXPECT(w_holes == 0, msg);
	PGL_EXPECT(w_on == on_edge, "winding changed the set of on-edge samples");
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	PGL_EXPECT(w_over == 0, "reversed edge covered a sample more than once");
	glDisable(GL_STENCIL_TEST);
#endif

	/* ---- 3. After clipping: an oversized split quad fills the viewport
	   exactly once. Vertices lie beyond +/-1 NDC so both triangles go through
	   the clipper, which rebuilds the shared diagonal. ---- */
	fill_clear();
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	fill_stencil_incr();
#endif
	{
		/* quad (-1.6,-1.6),(1.6,-1.6),(1.6,1.6),(-1.6,1.6), split on the
		   rising diagonal; both triangles extend past every frustum plane. */
		float quad[] = {
			-1.6f, -1.6f, 0.0f,
			 1.6f, -1.6f, 0.0f,
			 1.6f,  1.6f, 0.0f,

			-1.6f, -1.6f, 0.0f,
			 1.6f,  1.6f, 0.0f,
			-1.6f,  1.6f, 0.0f,
		};
		glEnableVertexAttribArray(PGL_ATTR_VERT);
		glVertexAttribPointer(PGL_ATTR_VERT, 3, GL_FLOAT, GL_FALSE, 0, quad);
		glDrawArrays(GL_TRIANGLES, 0, 6);
	}
	int r_holes = 0, r_over = 0;
	/* stay well inside so we never read a framebuffer border pixel */
	fill_scan_region(40, 40, WIDTH - 41, HEIGHT - 41, &r_holes, &r_over);
	snprintf(msg, sizeof(msg), "hole after clipping: %d interior samples", r_holes);
	PGL_EXPECT(r_holes == 0, msg);
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	snprintf(msg, sizeof(msg),
	         "clipped split covered samples != 1 at %d points", r_over);
	PGL_EXPECT(r_over == 0, msg);
	glDisable(GL_STENCIL_TEST);
#endif

	/* ---- 4. Viewport translation: rerun the sentinel edge in an offset
	   viewport of the same size; the translated edge stays watertight. ---- */
	const int vx = 31, vy = 47;
	glViewport(vx, vy, WIDTH, HEIGHT);
	fill_clear();
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	fill_stencil_incr();
#endif
	fill_shared_edge_pair(awx, awy, bwx, bwy,
	                      450.0f, 20.0f, 20.0f, 480.0f,
	                      WIDTH, HEIGHT, 0);
	int tax = fill_snap(awx + (float)vx), tay = fill_snap(awy + (float)vy);
	int tbx = fill_snap(bwx + (float)vx), tby = fill_snap(bwy + (float)vy);
	int t_on = 0, t_holes = 0, t_over = 0;
	fill_scan_edge(tax, tay, tbx, tby, &t_on, &t_holes, &t_over);
	snprintf(msg, sizeof(msg), "crack after viewport offset: %d/%d",
	         t_holes, t_on);
	PGL_EXPECT(t_holes == 0, msg);
	PGL_EXPECT(t_on == on_edge, "viewport offset changed on-edge sample count");
#if !defined(PGL_NO_DEPTH_NO_STENCIL) && !defined(PGL_NO_STENCIL)
	PGL_EXPECT(t_over == 0, "offset viewport covered a sample more than once");
	glDisable(GL_STENCIL_TEST);
#endif
	glViewport(0, 0, WIDTH, HEIGHT);
}
