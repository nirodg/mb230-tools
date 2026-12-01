/* mb230-gateway/display_gles2.c — GPU display backend (Mali-G51 / libmali EGL).
 *
 * The MB230's proprietary GPU is a Mali-G51 behind the vendor libmali
 * (Winsys: fbdev, Novatek platform). This backend drives it directly via
 * EGL/GLES — no DirectFB: the UI frame is uploaded as a GL texture and the
 * GPU does the blit + scanout onto its own display plane (verified on-device:
 * fullscreen EGL window renders above the live TV, which keeps playing
 * behind it).
 *
 * The UI itself still rasterises on the CPU (that is Open TV's toolkit
 * design — the port contract forbids changing it); this gateway moves the
 * frame upload, format handling, compositing and scanout onto the GPU, the
 * same "gles2" path Open TV declares for the kms-gles2 backend.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif

#define OTV_W 1920
#define OTV_H 1080

static long now_ms_local(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
#include "gateway/gateway.h"
#include "gateway/device.h"

/* Mali DDK fbdev native window */
typedef struct fbdev_window {
	unsigned short width;
	unsigned short height;
} fbdev_window;

static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLSurface g_surf = EGL_NO_SURFACE;
static EGLContext g_ctx = EGL_NO_CONTEXT;
static EGLConfig g_cfg;
static GLuint g_prog, g_vbo, g_tex;
static gw_surface screen;
static uint32_t *back_pix;
static int ok;
/* double-buffered PBOs: the CPU writes the next frame into one while the GPU
 * still reads the previous one — the 8 MB upload no longer stalls the pipe */
#define NPBO 2
static GLuint g_pbo[NPBO];
static int g_pbo_idx;

/* damage rect (from gw_display_damage, screen coords): the rows/cols the
 * launcher actually repainted this frame. The upload scan is confined to it
 * so an idle/animated frame no longer sweeps the whole 8.3 MB surface. */
static int g_dmg_valid;
static int g_dmg_x0, g_dmg_y0, g_dmg_x1, g_dmg_y1;

/* ── dev overlay (top-right): FPS + frame/upload/swap timings ───────────── */
static int g_dev = -1;              /* resolved from OTV_DEV on first present */
static char g_shot[200];            /* OTV_SHOT=<prefix>: frame dump target */
static int g_shot_on, g_shot_first, g_shot_count = 4;
static GLint g_u_tint = -1, g_u_tint_on = -1;   /* shader tint uniforms */
static uint32_t *g_shadow;          /* last uploaded frame (row-diff upload) */
static int g_shadow_ok;
static int g_up_rows, g_up_full;    /* last upload: rows sent / full frame? */
static long g_last_present_ms;
static long g_last_log_ms;
static float g_fps;
static float g_frame_ms, g_upload_ms, g_swap_ms;

/* 5x7 glyphs for the overlay (subset) */
typedef struct { char c; uint8_t row[7]; } Glyph;
static const Glyph devfont[] = {
	{' ',{0,0,0,0,0,0,0}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
	{'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}}, {'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
	{'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}}, {'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
	{'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
	{'W',{0x11,0x11,0x11,0x15,0x15,0x15,0x0A}}, {'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
	{'a',{0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F}}, {'i',{0x04,0x00,0x0C,0x04,0x04,0x04,0x0E}},
	{'m',{0x00,0x00,0x15,0x1B,0x11,0x11,0x11}}, {'s',{0x00,0x00,0x0F,0x10,0x0E,0x01,0x1E}},
	{'-',{0,0,0,0x1F,0,0,0}}, {'.',{0,0,0,0,0,0,0x04}},
	{'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
	{'2',{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3',{0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
	{'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
	{'6',{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
	{'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
	{'/',{0x01,0x01,0x02,0x04,0x08,0x10,0x10}}, {0,{0}}
};
static const uint8_t *dev_glyph(char c)
{
	for (int i = 0; devfont[i].c; i++)
		if (devfont[i].c == c)
			return devfont[i].row;
	return devfont[0].row;
}

static void dev_put_px(int x, int y, uint32_t v)
{
	if (x < 0 || y < 0 || x >= OTV_W || y >= OTV_H)
		return;
	screen.pix[(size_t)y * OTV_W + x] = v;
}

static void dev_text(int x, int y, int scale, const char *s, uint32_t col)
{
	for (; s && *s; s++) {
		const uint8_t *g = dev_glyph(*s);
		for (int ry = 0; ry < 7; ry++)
			for (int rx = 0; rx < 5; rx++)
				if (g[ry] & (1 << (4 - rx))) {
					for (int sy = 0; sy < scale; sy++)
						for (int sx = 0; sx < scale; sx++)
							dev_put_px(x + rx * scale + sx,
								   y + ry * scale + sy, col);
				}
		x += 6 * scale;
	}
}

static void dev_overlay(void)
{
	if (!g_dev)
		return;
	char line[48];
	int x = OTV_W - 430, y = 18;
	/* panel */
	for (int yy = 0; yy < 96; yy++)
		for (int xx = 0; xx < 412; xx++)
			dev_put_px(x + xx, y + yy, 0xD0000000 | 0x0E1630);
	snprintf(line, sizeof line, "FPS %.1f", g_fps);
	dev_text(x + 14, y + 10, 2, line, 0xFFB4FF8C);
	snprintf(line, sizeof line, "FRM %.0f ms", g_frame_ms);
	dev_text(x + 14, y + 32, 2, line, 0xFFE6E696);
	snprintf(line, sizeof line, "UPL %.1f ms", g_upload_ms);
	dev_text(x + 14, y + 54, 2, line, 0xFFB4E6E6);
	snprintf(line, sizeof line, "SWP %.1f ms", g_swap_ms);
	dev_text(x + 14, y + 76, 2, line, 0xFFE6B4E6);
	dev_text(x + 230, y + 10, 2, "Mali-G51", 0xFFFFFFFF);
}

static const char *shader_vs =
	"attribute vec2 a_pos;\n"
	"varying vec2 v_uv;\n"
	"void main() {\n"
	"  v_uv = vec2(a_pos.x * 0.5 + 0.5, 0.5 - a_pos.y * 0.5);\n"
	"  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
	"}\n";
static const char *shader_fs =
	"precision mediump float;\n"
	"varying vec2 v_uv;\n"
	"uniform sampler2D u_tex;\n"
	"uniform vec4 u_tint;\n"      /* rgb = tint colour, a = strength */
	"uniform float u_tint_on;\n"
	"void main() {\n"
	"  vec4 c = texture2D(u_tex, v_uv);\n"
	"  vec3 rgb = vec3(c.b, c.g, c.r);\n"  /* XRGB bytes come in as RGBA with R/B swapped */
	"  if (u_tint_on > 0.0) rgb = mix(rgb, u_tint.rgb, u_tint.a);\n"
	"  gl_FragColor = vec4(rgb, 1.0);\n"
	"}\n";

static GLuint make_prog(void)
{
	GLuint vs = glCreateShader(GL_VERTEX_SHADER);
	glShaderSource(vs, 1, &shader_vs, NULL);
	glCompileShader(vs);
	GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
	glShaderSource(fs, 1, &shader_fs, NULL);
	glCompileShader(fs);
	GLuint p = glCreateProgram();
	glAttachShader(p, vs);
	glAttachShader(p, fs);
	glBindAttribLocation(p, 0, "a_pos");
	glLinkProgram(p);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[512] = "";
		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		fprintf(stderr, "otv: shader link failed: %s\n", log);
	}
	glDeleteShader(vs);
	glDeleteShader(fs);
	return p;
}

int gw_display_open(void)
{
	const char *rbackend = otv_device_str("display", "backend", "kms-dumb");
	fprintf(stderr, "otv: display backend %s (Mali-G51 EGL, GPU present)\n",
		rbackend);

	g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (g_dpy == EGL_NO_DISPLAY) {
		fprintf(stderr, "otv: eglGetDisplay failed\n");
		return -1;
	}
	EGLint maj = 0, min = 0;
	if (!eglInitialize(g_dpy, &maj, &min)) {
		fprintf(stderr, "otv: eglInitialize failed 0x%x\n", eglGetError());
		return -1;
	}
	fprintf(stderr, "otv: EGL %d.%d (%s)\n", maj, min,
		eglQueryString(g_dpy, EGL_VENDOR) ? eglQueryString(g_dpy, EGL_VENDOR) : "?");

	const EGLint attrs[] = {
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 8,
		EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_NONE
	};
	EGLint ncfg = 0;
	if (!eglChooseConfig(g_dpy, attrs, &g_cfg, 1, &ncfg) || ncfg < 1) {
		fprintf(stderr, "otv: eglChooseConfig failed 0x%x\n", eglGetError());
		return -1;
	}

	fbdev_window win = { OTV_W, OTV_H };
	g_surf = eglCreateWindowSurface(g_dpy, g_cfg,
					(EGLNativeWindowType)&win, NULL);
	if (g_surf == EGL_NO_SURFACE) {
		fprintf(stderr, "otv: eglCreateWindowSurface failed 0x%x\n",
			eglGetError());
		return -1;
	}

	eglBindAPI(EGL_OPENGL_ES_API);
	/* GLES3 context: GL_BGRA texture upload is core there (ES2 only has it
	 * behind an optional EXT — the Mali returns INVALID_OPERATION). */
	const EGLint ctxattrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	g_ctx = eglCreateContext(g_dpy, g_cfg, EGL_NO_CONTEXT, ctxattrs);
	if (g_ctx == EGL_NO_CONTEXT) {
		fprintf(stderr, "otv: eglCreateContext failed 0x%x\n", eglGetError());
		return -1;
	}
	if (!eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) {
		fprintf(stderr, "otv: eglMakeCurrent failed 0x%x\n", eglGetError());
		return -1;
	}
	/* Pace swaps to the panel's native vsync (50/60 Hz) so animations run at
	 * native rate instead of free-running; OTV_VSYNC=0 disables it if the
	 * DDK presentation ignores or misbehaves with the swap interval. */
	{
		const char *vs = getenv("OTV_VSYNC");
		int interval = (vs && atoi(vs) == 0) ? 0 : 1;
		if (!eglSwapInterval(g_dpy, interval))
			fprintf(stderr, "otv: eglSwapInterval(%d) failed 0x%x\n",
				interval, eglGetError());
		else
			fprintf(stderr, "otv: vsync %s\n",
				interval ? "on (native rate)" : "off");
	}
	fprintf(stderr, "otv: GL %s / %s\n", glGetString(GL_VERSION),
		glGetString(GL_RENDERER));

	g_prog = make_prog();
	glUseProgram(g_prog);
	g_u_tint = glGetUniformLocation(g_prog, "u_tint");
	g_u_tint_on = glGetUniformLocation(g_prog, "u_tint_on");
	glUniform4f(g_u_tint, 0.f, 0.f, 0.f, 0.f);
	glUniform1f(g_u_tint_on, 0.f);
	glGenTextures(1, &g_tex);
	glBindTexture(GL_TEXTURE_2D, g_tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	/* BGRA rejected by this driver: upload as RGBA, swizzle in the shader */
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, OTV_W, OTV_H, 0,
		     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenBuffers(NPBO, g_pbo);
	for (int i = 0; i < NPBO; i++) {
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, g_pbo[i]);
		glBufferData(GL_PIXEL_UNPACK_BUFFER, (size_t)OTV_W * OTV_H * 4,
			     NULL, GL_STREAM_DRAW);
	}
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	g_pbo_idx = 0;

	const float quad[] = {
		-1.f, -1.f,  1.f, -1.f,  -1.f, 1.f,  1.f, 1.f,
	};
	glGenBuffers(1, &g_vbo);
	glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
	glViewport(0, 0, OTV_W, OTV_H);
	glDisable(GL_BLEND);

	/* Prime the scanout: the Mali fbdev WSI does not present the FIRST
	 * swap's drawn content (observed on-device — first texture swap shows
	 * black); a clear+swap here makes subsequent presents show correctly. */
	glClearColor(0.f, 0.f, 0.f, 1.f);
	glClear(GL_COLOR_BUFFER_BIT);
	eglSwapBuffers(g_dpy, g_surf);

	back_pix = malloc((size_t)OTV_W * OTV_H * 4);
	if (!back_pix) {
		fprintf(stderr, "otv: no memory for back buffer\n");
		return -1;
	}
	screen.w = OTV_W;
	screen.h = OTV_H;
	screen.stride = OTV_W * 4;
	screen.pix = back_pix;
	ok = 1;
	fprintf(stderr, "otv: page flip OK (Mali-G51 EGL)\n");
	return 0;
}

gw_surface *gw_display_fb(void)
{
	return ok ? &screen : NULL;
}

/* Row (sub-range) equality for the dirty-upload scan. memcmp() on this libc is
 * byte-wise and runs at ~380 MB/s (22 ms for a full 1920x1080 frame); a
 * 64-bit-word compare is ~4x faster. The range is confined to the damage
 * rect's columns so an animated frame compares only the pixels that could
 * have changed, not the whole row. */
static int row_same_range(const uint32_t *a, const uint32_t *b, int x0, int x1)
{
	/* branch-free xor-accumulate: gcc -O3 vectorises this to NEON (4 words
	 * per iteration) and there is no early-exit misprediction per row */
	uint32_t acc = 0;
	for (int i = x0; i < x1; i++)
		acc |= a[i] ^ b[i];
	return acc == 0;
}

/* Upload the CPU frame to the GPU texture, confined to the damage rect.
 *
 * A full 1920x1080 RGBA upload is 8.3 MB and costs ~27 ms on this SoC — more
 * than the whole CPU-side draw. The launcher already clips drawing to the
 * damage rect (gfx_set_base_clip) and keeps the surface persistent, so only
 * the damaged region can differ from what the texture already holds. We scan
 * just that region and upload the rows that actually changed; a screen switch
 * (full-frame damage) degenerates to one full upload, still through the PBO so
 * it stays asynchronous. */
static void upload_frame(void)
{
	uint32_t ss = (uint32_t)(screen.stride / 4);
	enum { NBAND = 64 };
	struct band { int y0, y1; };

	if (!g_shadow) {
		g_shadow = malloc((size_t)screen.stride * OTV_H);
		g_shadow_ok = g_shadow != NULL;
	}

	/* effective region to (re)scan: the launcher's damage rect, folded with
	 * the dev overlay (redrawn every present when OTV_DEV is on) */
	int x0 = 0, y0 = 0, x1 = OTV_W, y1 = OTV_H;
	if (g_dmg_valid) {
		x0 = g_dmg_x0; y0 = g_dmg_y0; x1 = g_dmg_x1; y1 = g_dmg_y1;
	}
	if (g_dev) {
		if (OTV_W - 430 < x0) x0 = OTV_W - 430;
		if (18 < y0) y0 = 18;
		if (OTV_W > x1) x1 = OTV_W;
		if (18 + 96 > y1) y1 = 18 + 96;
	}
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > OTV_W) x1 = OTV_W;
	if (y1 > OTV_H) y1 = OTV_H;
	if (x1 <= x0 || y1 <= y0) {
		g_up_rows = 0;
		g_up_full = 0;
		return;			/* nothing to upload */
	}

	int region_full = (x0 == 0 && y0 == 0 && x1 == OTV_W && y1 == OTV_H);

	glBindTexture(GL_TEXTURE_2D, g_tex);

	/* Full frame (screen switch / OTV_BENCH / first paint): straight to the
	 * PBO async path — no point scanning first. */
	if (region_full || !g_shadow_ok) {
		g_up_rows = OTV_H;
		g_up_full = 1;
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, g_pbo[g_pbo_idx]);
		GLvoid *m = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0,
					     (size_t)OTV_W * OTV_H * 4,
					     GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT |
					     GL_MAP_UNSYNCHRONIZED_BIT);
		if (m) {
			memcpy(m, screen.pix, (size_t)OTV_W * OTV_H * 4);
			glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OTV_W, OTV_H,
					GL_RGBA, GL_UNSIGNED_BYTE, 0);
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		} else {
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OTV_W, OTV_H,
					GL_RGBA, GL_UNSIGNED_BYTE, screen.pix);
		}
		g_pbo_idx = (g_pbo_idx + 1) % NPBO;
		if (g_shadow_ok)
			memcpy(g_shadow, screen.pix, (size_t)screen.stride * OTV_H);
		return;
	}

	/* Partial: scan only the damaged columns, across the damaged rows. */
	struct band b[NBAND];
	int nb = 0, changed = 0, y = y0;
	while (y < y1 && nb < NBAND) {
		if (row_same_range(screen.pix + (size_t)y * ss,
				   g_shadow + (size_t)y * ss, x0, x1)) {
			y++;
			continue;
		}
		int ry0 = y;
		while (y < y1 && !row_same_range(screen.pix + (size_t)y * ss,
						g_shadow + (size_t)y * ss, x0, x1))
			y++;
		b[nb].y0 = ry0;
		b[nb].y1 = y;
		nb++;
		changed += y - ry0;
	}

	g_up_rows = changed;
	g_up_full = (changed > OTV_H / 2 || nb >= NBAND);
	if (g_up_full) {
		/* degenerate to a full PBO upload (rare; huge damage region) */
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, g_pbo[g_pbo_idx]);
		GLvoid *m = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0,
					     (size_t)OTV_W * OTV_H * 4,
					     GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT |
					     GL_MAP_UNSYNCHRONIZED_BIT);
		if (m) {
			memcpy(m, screen.pix, (size_t)OTV_W * OTV_H * 4);
			glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OTV_W, OTV_H,
					GL_RGBA, GL_UNSIGNED_BYTE, 0);
		} else {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OTV_W, OTV_H,
					GL_RGBA, GL_UNSIGNED_BYTE, screen.pix);
		}
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		g_pbo_idx = (g_pbo_idx + 1) % NPBO;
		memcpy(g_shadow, screen.pix, (size_t)screen.stride * OTV_H);
		return;
	}
	if (!nb)
		return;			/* nothing changed: nothing to upload */

	glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)ss);
	for (int i = 0; i < nb; i++) {
		glTexSubImage2D(GL_TEXTURE_2D, 0, x0, b[i].y0, x1 - x0,
				b[i].y1 - b[i].y0, GL_RGBA, GL_UNSIGNED_BYTE,
				screen.pix + (size_t)b[i].y0 * ss + x0);
		for (int ry = b[i].y0; ry < b[i].y1; ry++)
			memcpy(g_shadow + (size_t)ry * ss + x0,
			       screen.pix + (size_t)ry * ss + x0,
			       (size_t)(x1 - x0) * 4);
	}
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

void gw_display_present(void)
{
	if (!ok)
		return;
	static long t0 = 0;
	long t_start = now_ms_local();
	if (!t0)
		t0 = t_start;
	if (g_dev < 0) {
		const char *dv = getenv("OTV_DEV");
		g_dev = dv && atoi(dv) == 0 ? 0 : 1;
	}
	static int shot_env;
	if (!shot_env) {
		shot_env = 1;
		const char *sh = getenv("OTV_SHOT");
		if (sh && *sh) {
			snprintf(g_shot, sizeof g_shot, "%s", sh);
			const char *f = getenv("OTV_SHOT_FIRST");
			const char *c = getenv("OTV_SHOT_COUNT");
			if (f)
				g_shot_first = atoi(f);
			if (c)
				g_shot_count = atoi(c);
			g_shot_on = 1;
		}
	}

	dev_overlay();

	upload_frame();
	g_dmg_valid = 0;
	long t_upload = now_ms_local();
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	/* optional frame dump (see host_shot) — before the swap, so the back
	 * buffer still holds exactly what is about to be scanned out */
	if (g_shot_on) {
		static int shot_n;
		if (shot_n >= g_shot_first && shot_n < g_shot_first + g_shot_count) {
			char path[256];
			snprintf(path, sizeof path, "%s%02d.argb", g_shot, shot_n);
			host_shot(path);
		}
		shot_n++;
	}
	eglSwapBuffers(g_dpy, g_surf);
	long t_swap = now_ms_local();

	/* rolling stats */
	if (g_last_present_ms) {
		float fr = (float)(t_start - g_last_present_ms);
		g_fps = 1000.f / fr;
		g_frame_ms = fr;
	}
	g_last_present_ms = t_start;
	g_upload_ms = (float)(t_upload - t_start);
	g_swap_ms = (float)(t_swap - t_upload);

	/* remote-visible stats: every ~2 s, mirror the on-screen overlay to
	 * stderr so a telnet session can read launcher.log for the numbers */
	if (!g_last_log_ms)
		g_last_log_ms = t_start;
	if (t_start - g_last_log_ms >= 2000) {
		fprintf(stderr,
			"otv: fps=%.1f frame=%.0fms upload=%.1fms swap=%.1fms "
			"rows=%d/%s\n",
			g_fps, g_frame_ms, g_upload_ms, g_swap_ms,
			g_up_rows, g_up_full ? "full" : "diff");
		g_last_log_ms = t_start;
	}
}

void gw_display_damage(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > OTV_W) x1 = OTV_W;
	if (y1 > OTV_H) y1 = OTV_H;
	g_dmg_x0 = x0; g_dmg_y0 = y0; g_dmg_x1 = x1; g_dmg_y1 = y1;
	g_dmg_valid = 1;
}

/* Screen tint (backlight dim, night light, colour temperature) is a uniform
 * mix in the present shader — a full-screen alpha blend on the CPU costs
 * ~16 ms per repaint for something the GPU does as part of the blit. */
int gw_display_tint(int r, int g, int b, int a)
{
	if (!ok || g_u_tint_on < 0)
		return 0;
	glUseProgram(g_prog);	/* the uniforms we set below belong to it */
	if (a <= 0) {
		glUniform1f(g_u_tint_on, 0.f);
		return 1;
	}
	glUniform4f(g_u_tint, r / 255.f, g / 255.f, b / 255.f, a / 255.f);
	glUniform1f(g_u_tint_on, 1.f);
	return 1;
}

/* ── frame dump for looking at the UI from a telnet session ─────────────
 * OTV_SHOT=<prefix> makes present() write <prefix>NN.argb (same 16-byte
 * "OTVS" header as the host backend, so os/tools/argb2png.py reads it).
 * Frames are decimated 4x — a full 1920x1080 dump is 8 MB, far too slow to
 * pull off the box over telnet; 480x270 is enough to eyeball rendering.
 * OTV_SHOT_FIRST / OTV_SHOT_COUNT select which presents to capture. */
void host_shot(const char *name)
{
	if (!ok || !screen.pix)
		return;
	static int want_gl = -1;
	if (want_gl < 0) {
		const char *v = getenv("OTV_SHOT_GL");
		want_gl = v && atoi(v) != 0;
	}
	/* OTV_SHOT_GL=1 grabs the framebuffer (post-shader, so the GPU tint is
	 * included) instead of the CPU surface — slower, but it is what the TV
	 * actually shows; rows come back bottom-up and RGBA, so flip to BGRX. */
	uint32_t *gl_pix = NULL;
	if (want_gl) {
		gl_pix = malloc((size_t)OTV_W * OTV_H * 4);
		if (gl_pix)
			glReadPixels(0, 0, OTV_W, OTV_H, GL_RGBA, GL_UNSIGNED_BYTE,
				     gl_pix);
	}
	int dw = OTV_W / 4, dh = OTV_H / 4;
	FILE *f = fopen(name, "wb");
	if (!f)
		return;
	uint32_t hdr[3] = { (uint32_t)dw, (uint32_t)dh, (uint32_t)(dw * 4) };
	fwrite("OTVS", 1, 4, f);
	fwrite(hdr, 4, 3, f);
	uint32_t *row = malloc((size_t)dw * 4);
	if (!row) {
		fclose(f);
		return;
	}
	uint32_t src_stride = screen.stride / 4;
	for (int y = 0; y < dh; y++) {
		const uint32_t *s;
		if (gl_pix)
			s = gl_pix + (size_t)(OTV_H - 1 - y * 4) * OTV_W;
		else
			s = screen.pix + (size_t)(y * 4) * src_stride;
		for (int x = 0; x < dw; x++) {
			uint32_t p = s[x * 4];
			/* GL reads RGBA bytes; the .argb format wants BGRX */
			row[x] = gl_pix ? (0xFF000000u | (p & 0xFF) << 16 |
					   (p & 0xFF00) | (p >> 16) & 0xFF)
					: p;
		}
		fwrite(row, 4, (size_t)dw, f);
	}
	free(gl_pix);
	free(row);
	fclose(f);
	fprintf(stderr, "otv: shot %s (%dx%d)\n", name, dw, dh);
}

void gw_display_close(void)
{
	if (g_dpy != EGL_NO_DISPLAY && ok) {
		/* clear the plane black and present once so our frame is not
		 * left stuck on screen after exit */
		glClearColor(0.f, 0.f, 0.f, 1.f);
		glClear(GL_COLOR_BUFFER_BIT);
		eglSwapBuffers(g_dpy, g_surf);
	}
	eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (g_surf != EGL_NO_SURFACE)
		eglDestroySurface(g_dpy, g_surf);
	if (g_ctx != EGL_NO_CONTEXT)
		eglDestroyContext(g_dpy, g_ctx);
	if (g_dpy != EGL_NO_DISPLAY)
		eglTerminate(g_dpy);
	g_surf = EGL_NO_SURFACE;
	g_ctx = EGL_NO_CONTEXT;
	g_dpy = EGL_NO_DISPLAY;
	free(back_pix);
	back_pix = NULL;
	ok = 0;
}
