/*
 * OpenGL render back end for the NV2A pushbuffer executor (nv2a_backend.h), for macOS: the counterpart of the D3D11
 * one in gpu_backend.c, without its extras (render scale, hi-res texture pack, sprite filters, frame grab).
 *
 * The executor decodes the game's pushbuffer and submits programmable vertices or transformed CPU triangles.
 * They are drawn here on the GPU, in an offscreen OpenGL 4.1 core context (CGL: no window, any thread): one
 * texture per guest colour surface, a depth/stencil buffer per zeta surface, textures decoded once and cached by
 * content. At flip() the surface on screen goes back into guest memory (a frame late, through a pixel buffer, so the
 * GPU is never waited for), and the toolkit's SDL window shows it from there, as it shows the CPU rasteriser's frames.
 * Other surfaces are sampled as live textures and go back only when the cache lets them go.
 *
 * Every call comes from the executor's thread, one at a time (nv2a_backend.h); the context is made current on
 * whichever thread calls. Surfaces are kept top row first (row 0 of a texture is the top of the picture), so guest
 * textures, render targets sampled as textures and read-back rows all agree.
 *
 * Android: OpenGL ES 3.0 in an EGL pbuffer context instead. ES has no BGRA vertex or texture formats, so there the
 * whole pipeline works with red and blue swapped (MVC2_GL_SWAP_RB): vertex colours and textures go in as their bytes
 * are (B, G, R, A), clear and blend colours and the colour write mask are swapped to match, and a read-back RGBA pixel
 * is then exactly the guest's B, G, R, A bytes.
 *
 * RECOMP_GPU=0 keeps the CPU rasteriser. RECOMP_GPU_PIXOFS=<px> moves the pixel centre (default 0.5, as on Windows).
 */
#if defined(__ANDROID__)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#define MVC2_GL_SWAP_RB 1
#define GL_FMT_PIXELS GL_RGBA
#define GLSL_HDR "#version 300 es\nprecision highp float;\nprecision highp int;\n"
#ifndef GL_CLAMP_TO_BORDER
#define GL_CLAMP_TO_BORDER GL_CLAMP_TO_EDGE   /* ES 3.0 has no border colour */
#endif
#else
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#define MVC2_GL_SWAP_RB 0
#define GL_FMT_PIXELS GL_BGRA
#define GLSL_HDR "#version 410 core\n"
#endif
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kernel/nv2a_backend.h"
#include "mvc2_vsh_glsl.h"
#include <windows.h>   /* QueryPerformanceFrequency (POSIX: the toolkit's compat layer) */

extern ptrdiff_t xbox_GetMemoryOffset(void);

#define MAX_RT   8
#define MAX_DS   4
#define MAX_TEX  768
#define VB_BYTES (8u * 1024u * 1024u)

typedef struct { uint32_t va, w, h, bpp, pitch, dirty, used; GLuint tex; } Rt;
typedef struct { uint32_t va, w, h; GLuint rb; } Ds;
typedef struct { uint32_t offset, w, h, color, pitch, used, vframe; uint64_t hash, thash, sig; GLuint tex; } TexEnt;
typedef struct { uint32_t key; GLuint s; } SampEnt;

#if defined(__ANDROID__)
static EGLDisplay s_dpy = EGL_NO_DISPLAY;
static EGLContext s_egl = EGL_NO_CONTEXT;
static EGLSurface s_esurf = EGL_NO_SURFACE;
#else
static CGLContextObj s_cgl;
#endif
static int s_failed, s_have_ctx;
static GLuint s_prog, s_fs, s_vao, s_vbo, s_fbo, s_white;
static GLint u_surf, u_tdim, u_textured, u_afunc, u_aref, u_flags, u_pixofs, u_tex;
static uint32_t s_vb_off;
static Rt s_rt[MAX_RT];
/* Render resolution (the launcher menu's, mvc2_render_percent): 100, 75, 50 or 25% of the guest's size, for speed.
 * Colour and depth surfaces are made that much smaller and drawn with the viewport to match; the shader works in the
 * guest's pixels, so nothing else changes. Below 100% the frame on screen goes to the window at its own size
 * (xbox_FramebufferWindowPresentRGBA, which the window stretches), so the copy back is smaller too; a surface that goes
 * back to guest memory is first brought to the guest's size on the GPU. A change applies at the next flip: the
 * surfaces are made again. */
static uint32_t s_pct = 100, s_pct_req = 100;
#define SC(v) ((uint32_t)(v) * s_pct / 100u ? (uint32_t)(v) * s_pct / 100u : 1u)
static GLuint s_fbo1x, s_tex1x;
static uint32_t s_w1x, s_h1x;
static Ds s_ds[MAX_DS];
static TexEnt s_tx[MAX_TEX];
static SampEnt s_samp[64];
static int s_nsamp;
static uint32_t s_frame, s_tick;
static GLuint s_bound_color, s_bound_ds;
static float s_pixofs = 0.5f;
static int s_noalpha;
static uint8_t *s_rb_buf;
static size_t s_rb_cap;

/* Where the time goes (RECOMP_GPU_STATS=1, and always on Android): every 2 s, ms in each call and the flips. */
#include <time.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double st_clear, st_draw, st_flip, st_last;
static unsigned st_draws, st_flips, st_rbs, st_tex_up, st_tex_reuse, st_merged;   /* merged: draws that went out as part of another */
static unsigned st_vsh_batches, st_vsh_vertices, st_vsh_fallbacks;
static int st_on = -1;
static void stats_tick(void)
{
    double t = now_ms();
    if (st_on < 0) {
#if defined(__ANDROID__)
        st_on = 1;
#else
        st_on = getenv("RECOMP_GPU_STATS") != NULL;
#endif
        st_last = t;
    }
    if (!st_on || t - st_last < 2000) return;
    {   /* the title's KickOff waits for the pushbuffer thread to take its flush (recomp_manual.c) */
        extern unsigned long long g_kick_wait_ticks;
        extern unsigned g_kick_waits, g_kick_long_waits;
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        fprintf(stderr, "[GPUGL] %.0f ms: %u flips, %u draws (%u merged into them), %u readbacks; ms in clear %.1f, draw %.1f, flip+readback %.1f;"
                " kick waits %u (%u long) %.1f ms; textures %u uploaded, %u found by content; GPU VSH %u batches/%u vertices, %u fallbacks\n", t - st_last, st_flips, st_draws,
                st_merged, st_rbs, st_clear, st_draw, st_flip, g_kick_waits, g_kick_long_waits,
                (double)g_kick_wait_ticks * 1000.0 / (double)f.QuadPart, st_tex_up, st_tex_reuse,
                st_vsh_batches, st_vsh_vertices, st_vsh_fallbacks);
        g_kick_wait_ticks = 0; g_kick_waits = g_kick_long_waits = 0;
    }
    st_clear = st_draw = st_flip = 0; st_draws = st_flips = st_rbs = st_merged = st_tex_up = st_tex_reuse = 0; st_last = t;
    st_vsh_batches = st_vsh_vertices = st_vsh_fallbacks = 0;
}

/* ---- context and pipeline --------------------------------------------------------------------------------------- */

static const char *k_vs =
    GLSL_HDR
    "layout(location = 0) in vec4 a_pos;\n"
    "layout(location = 1) in vec4 a_col;\n"
    "layout(location = 2) in vec2 a_uv;\n"
    "uniform vec2 u_surf; uniform float u_pixofs;\n"
    "out vec4 v_col; out vec2 v_uv;\n"
    "void main() {\n"
    "  float w = 1.0 / max(a_pos.w, 1e-20);\n"
    "  vec2 p = a_pos.xy + vec2(u_pixofs);\n"
    "  float nx = p.x / u_surf.x * 2.0 - 1.0;\n"
    "  float ny = p.y / u_surf.y * 2.0 - 1.0;          /* row 0 = top of the surface */\n"
    "  float nz = clamp(a_pos.z / 16777215.0, 0.0, 1.0) * 2.0 - 1.0;\n"
    "  gl_Position = vec4(nx * w, ny * w, nz * w, w);\n"
    "  v_col = a_col; v_uv = a_uv;\n"
    "}\n";

static const char *k_fs =
    GLSL_HDR
    "uniform sampler2D u_tex; uniform vec2 u_tdim; uniform int u_textured, u_afunc, u_flags; uniform float u_aref;\n"
    "in vec4 v_col; in vec2 v_uv; layout(location = 0) out vec4 o_col;\n"
    "void main() {\n"
    "  vec4 c = v_col;\n"
    "  if (u_textured != 0) {\n"
    "    vec4 t = texture(u_tex, v_uv / u_tdim);\n"
    "    if ((u_flags & 5) != 0) t.a = 1.0;\n"
    "    if ((u_flags & 2) != 0) t.rgb = vec3(1.0);\n"
    "    c *= t;\n"
    "  }\n"
    "  float a = c.a * 255.0, r = u_aref; bool ok = true;\n"
    "  if (u_afunc == 0x200) ok = false; else if (u_afunc == 0x201) ok = a < r - 0.5;\n"
    "  else if (u_afunc == 0x202) ok = abs(a - r) < 0.5; else if (u_afunc == 0x203) ok = a < r + 0.5;\n"
    "  else if (u_afunc == 0x204) ok = a > r + 0.5; else if (u_afunc == 0x205) ok = abs(a - r) >= 0.5;\n"
    "  else if (u_afunc == 0x206) ok = a > r - 0.5;\n"
    "  if (!ok) discard;\n"
    "  o_col = c;\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "[GPUGL] shader: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

/* An offscreen context of our own, current on the calling thread. */
static int ctx_create(void)
{
#if defined(__ANDROID__)
    static const EGLint cfg_attrs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    static const EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    static const EGLint pb_attrs[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLConfig cfg;
    EGLint n = 0;
    s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_dpy == EGL_NO_DISPLAY || !eglInitialize(s_dpy, NULL, NULL)) { fprintf(stderr, "[GPUGL] no EGL display\n"); return 0; }
    if (!eglChooseConfig(s_dpy, cfg_attrs, &cfg, 1, &n) || n < 1) { fprintf(stderr, "[GPUGL] no ES 3 pbuffer config\n"); return 0; }
    s_egl = eglCreateContext(s_dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    s_esurf = eglCreatePbufferSurface(s_dpy, cfg, pb_attrs);
    if (s_egl == EGL_NO_CONTEXT || s_esurf == EGL_NO_SURFACE) { fprintf(stderr, "[GPUGL] no ES 3 context (0x%X)\n", eglGetError()); return 0; }
    return eglMakeCurrent(s_dpy, s_esurf, s_esurf, s_egl) == EGL_TRUE;
#else
    CGLPixelFormatAttribute attrs[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
        kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, (CGLPixelFormatAttribute)0 };
    CGLPixelFormatObj pf = NULL;
    GLint npix = 0;
    if (CGLChoosePixelFormat(attrs, &pf, &npix) != kCGLNoError || !pf) { fprintf(stderr, "[GPUGL] no pixel format\n"); return 0; }
    if (CGLCreateContext(pf, NULL, &s_cgl) != kCGLNoError) { CGLDestroyPixelFormat(pf); fprintf(stderr, "[GPUGL] no context\n"); return 0; }
    CGLDestroyPixelFormat(pf);
    CGLSetCurrentContext(s_cgl);
    return 1;
#endif
}

static void ctx_release(void)
{
#if defined(__ANDROID__)
    eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
#else
    CGLSetCurrentContext(NULL);
#endif
}

static int gl_init(void)
{
    GLint ok = 0;
    GLuint vs, fs;
    uint32_t white = 0xFFFFFFFFu;

    if (!ctx_create()) return 0;
    s_have_ctx = 1;

    vs = compile(GL_VERTEX_SHADER, k_vs);
    fs = compile(GL_FRAGMENT_SHADER, k_fs);
    if (!vs || !fs) return 0;
    s_prog = glCreateProgram();
    glAttachShader(s_prog, vs);
    glAttachShader(s_prog, fs);
    glLinkProgram(s_prog);
    glGetProgramiv(s_prog, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    s_fs = fs;                    /* shared by translated vertex shader programs */
    if (!ok) { fprintf(stderr, "[GPUGL] link failed\n"); return 0; }
    u_surf = glGetUniformLocation(s_prog, "u_surf");
    u_tdim = glGetUniformLocation(s_prog, "u_tdim");
    u_textured = glGetUniformLocation(s_prog, "u_textured");
    u_afunc = glGetUniformLocation(s_prog, "u_afunc");
    u_aref = glGetUniformLocation(s_prog, "u_aref");
    u_flags = glGetUniformLocation(s_prog, "u_flags");
    u_pixofs = glGetUniformLocation(s_prog, "u_pixofs");
    u_tex = glGetUniformLocation(s_prog, "u_tex");
    glUseProgram(s_prog);
    glUniform1i(u_tex, 0);

    glGenVertexArrays(1, &s_vao);
    glBindVertexArray(s_vao);
    glGenBuffers(1, &s_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glBufferData(GL_ARRAY_BUFFER, VB_BYTES, NULL, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Nv2aVertex), (void *)offsetof(Nv2aVertex, x));
    glEnableVertexAttribArray(1);   /* 0xAARRGGBB: bytes B, G, R, A */
#if MVC2_GL_SWAP_RB
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Nv2aVertex), (void *)offsetof(Nv2aVertex, diffuse));
#else
    glVertexAttribPointer(1, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Nv2aVertex), (void *)offsetof(Nv2aVertex, diffuse));
#endif
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Nv2aVertex), (void *)offsetof(Nv2aVertex, u));

    glGenFramebuffers(1, &s_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);

    glGenTextures(1, &s_white);
    glBindTexture(GL_TEXTURE_2D, s_white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, &white);

    glDisable(GL_CULL_FACE);        /* culling is done on the triangles, below */
    glDisable(GL_DITHER);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    {
        const char *e = getenv("RECOMP_GPU_PIXOFS");
        if (e) { s_pixofs = (float)atof(e); if (s_pixofs < 0) s_pixofs = 0; }
    }
    fprintf(stderr, "[GPUGL] OpenGL back end up on '%s' (%s)\n", (const char *)glGetString(GL_RENDERER),
            (const char *)glGetString(GL_VERSION));
    return glGetError() == GL_NO_ERROR || 1;
}

/* The executor's thread owns the context from its first call. */
static int gl_ready(void)
{
    if (s_failed || !s_have_ctx) return 0;
#if defined(__ANDROID__)
    if (eglGetCurrentContext() != s_egl) eglMakeCurrent(s_dpy, s_esurf, s_esurf, s_egl);
#else
    if (CGLGetCurrentContext() != s_cgl) CGLSetCurrentContext(s_cgl);
#endif
    return 1;
}

/* Colours as the GL side holds them: as they are, or red and blue swapped (ES, see the top). */
static void rgba_of(uint32_t argb, float c[4])
{
    float r = ((argb >> 16) & 255) / 255.0f, g = ((argb >> 8) & 255) / 255.0f, b = (argb & 255) / 255.0f;
    c[0] = MVC2_GL_SWAP_RB ? b : r; c[1] = g; c[2] = MVC2_GL_SWAP_RB ? r : b; c[3] = ((argb >> 24) & 255) / 255.0f;
}

/* ---- surfaces ------------------------------------------------------------------------------------------------------ */

static void readback(Rt *rt);
static void flush_draws(void);

static Rt *get_rt(const Nv2aSurface *s)
{
    int i, free_i = -1, lru = 0;
    for (i = 0; i < MAX_RT; i++) {
        if (s_rt[i].tex && s_rt[i].va == s->color_va && s_rt[i].w == s->width && s_rt[i].h == s->height) {
            s_rt[i].used = s_tick; s_rt[i].pitch = s->pitch; s_rt[i].bpp = s->bytes_per_pixel;
            return &s_rt[i];
        }
        if (!s_rt[i].tex && free_i < 0) free_i = i;
        if (s_rt[i].tex && s_rt[i].used < s_rt[lru].used) lru = i;
    }
    if (free_i < 0) {
        free_i = lru;
        if (s_rt[free_i].dirty) readback(&s_rt[free_i]);   /* drawn since its last copy: keep what it holds */
        if (s_bound_color == s_rt[free_i].tex) s_bound_color = 0;
        glDeleteTextures(1, &s_rt[free_i].tex);
        s_rt[free_i].tex = 0;
    }
    {
        Rt *r = &s_rt[free_i];
        glGenTextures(1, &r->tex);
        glBindTexture(GL_TEXTURE_2D, r->tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)SC(s->width), (GLsizei)SC(s->height), 0,
                     GL_FMT_PIXELS, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        r->va = s->color_va; r->w = s->width; r->h = s->height; r->pitch = s->pitch; r->bpp = s->bytes_per_pixel;
        r->used = s_tick; r->dirty = 0;
        return r;
    }
}

static Ds *get_ds(const Nv2aSurface *s, uint32_t zva)
{
    int i, slot = -1;
    if (!zva) return NULL;
    for (i = 0; i < MAX_DS; i++)
        if (s_ds[i].rb && s_ds[i].va == zva && s_ds[i].w == s->width && s_ds[i].h == s->height) return &s_ds[i];
    for (i = 0; i < MAX_DS; i++) if (!s_ds[i].rb) { slot = i; break; }
    if (slot < 0) {
        slot = (int)(s_tick & (MAX_DS - 1));
        if (s_bound_ds == s_ds[slot].rb) s_bound_ds = 0;
        glDeleteRenderbuffers(1, &s_ds[slot].rb);
    }
    glGenRenderbuffers(1, &s_ds[slot].rb);
    glBindRenderbuffer(GL_RENDERBUFFER, s_ds[slot].rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (GLsizei)SC(s->width),
                          (GLsizei)SC(s->height));
    s_ds[slot].va = zva; s_ds[slot].w = s->width; s_ds[slot].h = s->height;
    return &s_ds[slot];
}

static void bind_target(Rt *rt, Ds *ds)
{
    GLuint c = rt->tex, d = ds ? ds->rb : 0;
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    if (c != s_bound_color) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
        s_bound_color = c;
    }
    if (d != s_bound_ds) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, d);
        s_bound_ds = d;
    }
    glViewport(0, 0, (GLsizei)SC(rt->w), (GLsizei)SC(rt->h));
}

/* Make rt the read framebuffer at the guest's size: as it is at 1x, else reduced into a 1x scratch surface. */
static void bind_read_1x(Rt *rt)
{
    bind_target(rt, NULL);
    if (s_pct != 100) {
        if (!s_fbo1x) { glGenFramebuffers(1, &s_fbo1x); glGenTextures(1, &s_tex1x); }
        if (s_w1x != rt->w || s_h1x != rt->h) {
            glBindTexture(GL_TEXTURE_2D, s_tex1x);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)rt->w, (GLsizei)rt->h, 0, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_fbo1x);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_tex1x, 0);
            s_w1x = rt->w; s_h1x = rt->h;
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_fbo1x);
        glBlitFramebuffer(0, 0, (GLint)SC(rt->w), (GLint)SC(rt->h), 0, 0, (GLint)rt->w, (GLint)rt->h,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, s_fbo1x);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_fbo);   /* the next bind_target binds both again */
    }
    glReadBuffer(GL_COLOR_ATTACHMENT0);
}

/* ---- textures ------------------------------------------------------------------------------------------------------ */

static uint32_t tex_bytes(const Nv2aTexture *t)
{
    uint32_t px = t->width * t->height;
    switch (t->color) {
    case 0x0C: return px / 2 < 8 ? 8 : px / 2;                 /* DXT1 */
    case 0x0E: case 0x0F: return px < 16 ? 16 : px;            /* DXT3/5 */
    case 0x00: case 0x01: case 0x0B: case 0x19: return px;
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x10: case 0x11: case 0x1A: case 0x1B: return px * 2;
    }
    return px * 4;
}

static uint64_t hash_bytes(const uint8_t *p, uint32_t n)
{
    const uint64_t K = 0x9E3779B97F4A7C15ull;
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull, c = 0xA4093822299F31D0ull, d = 0x082EFA98EC4E6C89ull;
    uint32_t i, q = n / 32;
    for (i = 0; i < q; i++) {
        uint64_t w[4];
        memcpy(w, p + (size_t)i * 32, 32);
        a = (a ^ w[0]) * K; a ^= a >> 29;
        b = (b ^ w[1]) * K; b ^= b >> 29;
        c = (c ^ w[2]) * K; c ^= c >> 29;
        d = (d ^ w[3]) * K; d ^= d >> 29;
    }
    for (i = q * 32; i < n; i++) { a = (a ^ p[i]) * K; a ^= a >> 29; }
    a ^= (b << 17) | (b >> 47); a *= K;
    a ^= (c << 31) | (c >> 33); a *= K;
    a ^= (d << 7) | (d >> 57); a *= K;
    return a ^ (a >> 32);
}

/* Cheap content signature: the full hash up to 32 KB, else one spread word per KB plus the last. */
static uint64_t sample_sig(const uint8_t *p, uint32_t n)
{
    const uint64_t K = 0x9E3779B97F4A7C15ull;
    uint32_t nw = n / 8, ns, step, i;
    uint64_t a = 0x452821E638D01377ull, w;
    if (n <= 32768) return hash_bytes(p, n);
    ns = n / 1024; if (ns < 64) ns = 64; if (ns > 512) ns = 512;
    step = nw / ns;
    for (i = 0; i < ns; i++) { memcpy(&w, p + (size_t)i * step * 8, 8); a = (a ^ w) * K; a ^= a >> 29; }
    memcpy(&w, p + (size_t)(nw - 1) * 8, 8);
    a = (a ^ w) * K; a ^= a >> 29;
    return a;
}

/* Guest RAM (64 MB) and its contiguous and tiled views: a garbage texture address is skipped, not read. */
static int tex_range_ok(uint32_t va, uint32_t n)
{
    static const uint32_t base[3] = { 0x00000000u, 0x80000000u, 0xF0000000u };
    const uint32_t size = 0x04000000u;
    int i;
    for (i = 0; i < 3; i++)
        if (va - base[i] < size && n <= size - (va - base[i])) return 1;
    return 0;
}

static int tex_ok(const Nv2aTexture *t)
{
    return t->width && t->width <= 4096 && t->height && t->height <= 4096 && tex_range_ok(t->offset, tex_bytes(t))
        && (t->color != 0x0B || !t->palette || tex_range_ok(t->palette, 1024));
}

static GLuint upload(TexEnt *e, const Nv2aTexture *t)
{
    uint32_t *argb = (uint32_t *)malloc((size_t)t->width * t->height * 4);
    if (!argb) return 0;
    if (!nv2a_backend_decode_texture(t, argb)) { free(argb); return 0; }
    /* Changed content gets a new texture object rather than new contents in the old one: draws still queued may be
     * reading the old one, and re-specifying it made the driver wait for them (a full GPU stall, many times a frame
     * while sprite pages change). Deleting it is deferred by the driver until they are done. */
    if (e->tex) glDeleteTextures(1, &e->tex);
    glGenTextures(1, &e->tex);
    glBindTexture(GL_TEXTURE_2D, e->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)t->width, (GLsizei)t->height, 0, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, argb);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    free(argb);
    return e->tex;
}

/* A MUGEN character's picture in place of a guest texture (mvc2_mugen_tex_override), cached by its key */
int mvc2_mugen_tex_override(uint32_t offset, uint32_t w, uint32_t h, const uint8_t **rgba, uint64_t *key);
static GLuint override_tex(const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t key)
{
    static struct { uint64_t key; GLuint tex; } c[8];
    static int next;
    uint8_t *buf;
    uint32_t i;
    int k;
    for (k = 0; k < 8; k++) if (c[k].tex && c[k].key == key) return c[k].tex;
    if (!(buf = (uint8_t *)malloc((size_t)w * h * 4))) return s_white;
    for (i = 0; i < w * h; i++) {
        buf[i * 4 + (MVC2_GL_SWAP_RB ? 2 : 0)] = rgba[i * 4]; buf[i * 4 + 1] = rgba[i * 4 + 1];
        buf[i * 4 + (MVC2_GL_SWAP_RB ? 0 : 2)] = rgba[i * 4 + 2]; buf[i * 4 + 3] = rgba[i * 4 + 3];
    }
    k = next++ & 7;
    flush_draws();
    if (c[k].tex) glDeleteTextures(1, &c[k].tex);
    glGenTextures(1, &c[k].tex);
    glBindTexture(GL_TEXTURE_2D, c[k].tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    free(buf);
    c[k].key = key;
    return c[k].tex;
}

static GLuint get_tex(const Nv2aTexture *t)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t n;
    uint64_t pal = 0, sig, th;
    int i, free_i = -1, lru = 0;
    TexEnt *e = NULL;

    if (!tex_ok(t)) return s_white;
    {   /* a MUGEN character's picture instead (a portrait the stand-in's art is in) */
        const uint8_t *ov; uint64_t ok;
        if (mvc2_mugen_tex_override(t->offset, t->width, t->height, &ov, &ok)) { s_noalpha = 0; return override_tex(ov, t->width, t->height, ok); }
    }
    s_noalpha = (t->color == 0x1E || t->color == 0x1F || t->color == 0x07) ? 1 : 0;
    /* A surface the game drew into: the live texture. */
    for (i = 0; i < MAX_RT; i++)
        if (s_rt[i].tex && s_rt[i].va == t->offset && s_rt[i].w == t->width && s_rt[i].h == t->height) return s_rt[i].tex;

    n = tex_bytes(t);
    if (t->color == 0x0B && t->palette) pal = hash_bytes(mem + t->palette, 1024) * 31u;
    for (i = 0; i < MAX_TEX; i++) {
        TexEnt *c = &s_tx[i];
        if (!c->tex) { if (free_i < 0) free_i = i; continue; }
        if (c->offset == t->offset && c->w == t->width && c->h == t->height && c->color == t->color && c->pitch == t->pitch) { e = c; break; }
        if (c->used < s_tx[lru].used) lru = i;
    }
    sig = sample_sig(mem + t->offset, n);
    if (e) {
        e->used = s_tick;
        /* Verified this frame and unchanged by signature: as it is. Otherwise the full hash decides. */
        if (e->vframe == s_frame + 1 && e->sig == sig && (e->thash ^ pal) == e->hash) return e->tex;
        th = hash_bytes(mem + t->offset, n);
        if ((th ^ pal) == e->hash) { e->thash = th; e->sig = sig; e->vframe = s_frame + 1; return e->tex; }
    } else {
        th = hash_bytes(mem + t->offset, n);
    }
    /* New contents at this address. MvC2 rewrites a few shared sprite pages with the tiles of each animation frame,
     * and the frames come round again, so the texture for these contents is often cached already: look for it by
     * content before uploading (an upload is a GPU copy and a submission on Mali, ~9% of the pushbuffer thread in a
     * fight). New contents go in a slot of their own rather than over the old ones, which stay cached for the next
     * time they come round; the two swap places so that this address finds its current contents first.
     * MVC2_GL_TEXCAS=0 overwrites in place, as before. */
    {
        static int cas = -1;
        uint64_t key = th ^ pal;
        int ei = e ? (int)(e - s_tx) : -1, hit = -1, slot = -1, old_lru = -1, k;
        TexEnt *c;
        if (cas < 0) { const char *v = getenv("MVC2_GL_TEXCAS"); cas = !(v && v[0] == '0'); }
        if (cas) {
            for (i = 0; i < MAX_TEX; i++) {
                c = &s_tx[i];
                if (!c->tex) { if (slot < 0) slot = i; continue; }
                if (i == ei) continue;
                if (hit < 0 && c->hash == key && c->thash == th && c->w == t->width && c->h == t->height
                        && c->color == t->color && c->pitch == t->pitch) hit = i;
                if (old_lru < 0 || c->used < s_tx[old_lru].used) old_lru = i;
            }
        } else if (ei < 0) {
            slot = free_i >= 0 ? free_i : lru;
        }
        k = hit >= 0 ? hit : slot >= 0 ? slot : (old_lru >= 0 && ei >= 0 && s_tx[old_lru].used != s_tick) ? old_lru
          : ei >= 0 ? ei : (old_lru >= 0 ? old_lru : 0);
        c = &s_tx[k];
        c->offset = t->offset; c->w = t->width; c->h = t->height; c->color = t->color; c->pitch = t->pitch;
        c->used = s_tick;
        if (hit >= 0) {
            st_tex_reuse++;
        } else {
            st_tex_up++;
            flush_draws();               /* a queued draw may sample the texture this replaces */
            if (!upload(c, t)) { c->vframe = 0; c->hash = 0; return s_white; }
            c->thash = th; c->hash = key;
        }
        c->sig = sig; c->vframe = s_frame + 1;
        if (ei >= 0 && ei != k) { TexEnt tmp = s_tx[ei]; s_tx[ei] = s_tx[k]; s_tx[k] = tmp; c = &s_tx[ei]; }
        return c->tex;
    }
}

static GLenum wrap_mode(uint32_t m)
{
    switch (m) {
    case 2: return GL_MIRRORED_REPEAT;
    case 3: case 5: return GL_CLAMP_TO_EDGE;
    case 4: return GL_CLAMP_TO_BORDER;
    }
    return GL_REPEAT;
}

static GLuint get_sampler(const Nv2aTexture *t)
{
    uint32_t minf = (t->filter >> 16) & 0xFF, magf = (t->filter >> 24) & 0xF;
    uint32_t key = (minf == 1 ? 1u : 0u) | (magf == 1 ? 2u : 0u) | (t->addr_u & 7u) << 2 | (t->addr_v & 7u) << 5;
    int i;
    GLuint s;
    for (i = 0; i < s_nsamp; i++) if (s_samp[i].key == key) return s_samp[i].s;
    glGenSamplers(1, &s);
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, (key & 1) ? GL_NEAREST : GL_LINEAR);
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, (key & 2) ? GL_NEAREST : GL_LINEAR);
    glSamplerParameteri(s, GL_TEXTURE_WRAP_S, (GLint)wrap_mode(t->addr_u));
    glSamplerParameteri(s, GL_TEXTURE_WRAP_T, (GLint)wrap_mode(t->addr_v));
    if (s_nsamp < 64) { s_samp[s_nsamp].key = key; s_samp[s_nsamp].s = s; s_nsamp++; }
    return s;
}

/* ---- state: NV2A speaks OpenGL's own enums ------------------------------------------------------------------------- */

static GLenum blend_factor(uint32_t f)
{
    switch (f) {
    case 0: return GL_ZERO;
    case 1: return GL_ONE;
    case 0x300: case 0x301: case 0x302: case 0x303: case 0x304: case 0x305: case 0x306: case 0x307: case 0x308:
    case 0x8001: case 0x8002: case 0x8003: case 0x8004:
        return (GLenum)f;
    }
    return GL_ONE;
}

static GLenum blend_eq(uint32_t e)
{
    switch (e) {
    case 0x8007: return GL_MIN;
    case 0x8008: return GL_MAX;
    case 0x800A: return GL_FUNC_SUBTRACT;
    case 0x800B: return GL_FUNC_REVERSE_SUBTRACT;
    }
    return GL_FUNC_ADD;
}

static GLenum cmp_func(uint32_t f) { return f >= 0x200 && f <= 0x207 ? (GLenum)f : GL_ALWAYS; }

static GLenum sten_op(uint32_t o)
{
    switch (o) {
    case 0: return GL_ZERO;
    case 0x1E01: return GL_REPLACE;
    case 0x1E02: return GL_INCR;
    case 0x1E03: return GL_DECR;
    case 0x150A: return GL_INVERT;
    case 0x8507: return GL_INCR_WRAP;
    case 0x8508: return GL_DECR_WRAP;
    }
    return GL_KEEP;
}

static void apply_state(const Nv2aRenderState *r, int have_ds)
{
    if (r->blend_enable) {
        GLenum src = blend_factor(r->blend_src), dst = blend_factor(r->blend_dst);
        if (dst == GL_SRC_ALPHA_SATURATE) dst = GL_ONE;
        glEnable(GL_BLEND);
        glBlendFunc(src, dst);
        glBlendEquation(blend_eq(r->blend_eq));
        { float c[4]; rgba_of(r->blend_color, c); glBlendColor(c[0], c[1], c[2], c[3]); }
    } else {
        glDisable(GL_BLEND);
    }
    {
        GLboolean red = (r->color_mask & 0x00010000u) != 0, blue = (r->color_mask & 1u) != 0;
        glColorMask(MVC2_GL_SWAP_RB ? blue : red, (r->color_mask & 0x100u) != 0, MVC2_GL_SWAP_RB ? red : blue,
                    (r->color_mask & 0x01000000u) != 0);
    }
    if (have_ds && r->depth_test_enable) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(cmp_func(r->depth_func));
        glDepthMask(r->depth_write ? GL_TRUE : GL_FALSE);
    } else {
        glDisable(GL_DEPTH_TEST);   /* also stops depth writes, as D3D's DepthEnable = FALSE */
    }
    if (have_ds && r->stencil_enable) {
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(cmp_func(r->stencil_func), (GLint)(r->stencil_ref & 0xFF), r->stencil_func_mask & 0xFF);
        glStencilMask(r->stencil_write_mask & 0xFF);
        glStencilOp(sten_op(r->stencil_fail), sten_op(r->stencil_zfail), sten_op(r->stencil_zpass));
    } else {
        glDisable(GL_STENCIL_TEST);
    }
}

/* ---- the back end -------------------------------------------------------------------------------------------------- */

static int s_applied_ok;             /* the draw queue's cache of render state is what GL has (below) */

static void gl_clear(const Nv2aSurface *s, const Nv2aRenderState *rs, uint32_t flags, uint32_t argb, uint32_t zst)
{
    Rt *rt;
    Ds *ds;
    GLbitfield mask = 0;
    double t0 = now_ms();
    if (!gl_ready()) return;
    flush_draws();
    s_applied_ok = 0;                /* the masks below are render state */
    rt = get_rt(s);
    ds = get_ds(s, rs->zeta_va);
    bind_target(rt, ds);
    glDisable(GL_SCISSOR_TEST);
    if (flags & 0xF0) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        { float c[4]; rgba_of(argb, c); glClearColor(c[0], c[1], c[2], c[3]); }
        mask |= GL_COLOR_BUFFER_BIT;
        rt->dirty = 1;
    }
    if (ds && (flags & 1)) { glDepthMask(GL_TRUE); glClearDepthf((float)(zst >> 8) / 16777215.0f); mask |= GL_DEPTH_BUFFER_BIT; }
    if (ds && (flags & 2)) { glStencilMask(0xFF); glClearStencil((GLint)(zst & 0xFF)); mask |= GL_STENCIL_BUFFER_BIT; }
    if (mask) glClear(mask);
    st_clear += now_ms() - t0;
}

static int is_front(float area, uint32_t front_face)
{
    /* y grows downwards in surface pixels, so a positive area is clockwise. */
    return front_face == 0x901 ? area < 0.0f : area > 0.0f;
}

/* Draws are queued and merged. Consecutive draws into the same surface with the same texture, sampler and render
 * state go to the GPU as one glDrawArrays: MvC2 draws a fight as a few hundred small batches a frame (sprite strips,
 * one or two quads each), mostly in long runs that differ only in their vertices, and on a Mali-G68 the driver's
 * cost per draw (a vertex-buffer map, the state, seven uniforms, the draw) was most of the pushbuffer thread's GL
 * time. Triangles within one draw are rasterised, blended and depth-tested in order, so the picture is the one the
 * separate draws gave. The queue goes out before anything else touches GL (a clear, a flip, a read-back, a texture
 * upload, which may delete a texture a queued draw samples) and when the next draw differs. Render state and
 * uniforms are only set when they change. MVC2_GL_MERGE=0 draws each batch at once, as before. */
typedef struct {
    Nv2aSurface s;
    Nv2aRenderState r;
    GLuint tex, smp;
    int textured, flags;
    float tw, th;
} DrawKey;

#define STAGE_VERTS (VB_BYTES / sizeof(Nv2aVertex))
static Nv2aVertex *s_stage;          /* the queued draw's vertices, then the incoming draw's */
static uint32_t s_pn;                /* vertices queued */
static DrawKey s_pk;                 /* the queued draw */
static Nv2aRenderState s_applied;
static int s_applied_ds;
static struct { float sw, sh, tw, th, aref; int textured, afunc, flags, ok; } s_uni;

/* Translated vertex programs share the fragment shader and render state with the CPU-transform path. The
 * vertex layout and used constant registers are fixed by the program, so consecutive compatible raw draws
 * can still be merged. A failed translation stays in the cache as a CPU fallback. */
#define MAX_VSH_PROGRAMS 64
typedef struct {
    GLuint prog, vao;
    uint32_t count, input_count, n_constants, constants[NV2A_VSH_CONSTANTS];
    uint32_t set_size, sets;                 /* vec4s in one constant set, sets in one draw (16 KB) */
    int rel;                                 /* relative addressing: a set is all 192 registers */
    uint8_t slot[NV2A_VSH_CONSTANTS];        /* each register's place in a set */
    Nv2aVshInstruction instructions[NV2A_VSH_SLOTS];
    GLint surf, pixofs, aa, uvscale, tdim, textured, afunc, aref, flags;
    int verified;
    struct { float sw, sh, tw, th, ux, uy, aref; uint32_t ax, ay; int textured, afunc, flags, ok; } uni;
} GlVshProgram;

static GlVshProgram s_vsh_cache[MAX_VSH_PROGRAMS], *s_vsh_last, *s_vsh_pending;
static unsigned s_vsh_n;
static uint32_t s_vsh_generation, s_vsh_start;
static GLuint s_vsh_vbo, s_vsh_feedback;
static uint32_t s_vsh_off, s_vsh_count;
static uint8_t *s_vsh_stage;
static DrawKey s_vsh_key;
static float s_vsh_uvscale[2];
static int s_vsh_verify = -1, s_gpu_cull;

/* The programs' constants. MvC2 changes them between most batches (each sprite's and character's position), and
 * with one set of them for a draw, a draw could only take the batches that followed with the same constants: about
 * one in 18 was merged, against one in 4 on the CPU-transform path, and on a phone the extra draws made the GPU
 * programs slower than the CPU's. So a draw carries up to `sets` sets, each vertex its set's number after its
 * inputs, and takes every compatible batch whatever its constants. A set is only the registers the program reads
 * (2-18 in MvC2), or all 192 with relative addressing. The sets go up in a uniform buffer used as a ring, written
 * unsynchronized like the vertex buffer and bound by range: a float texture first (glTexSubImage2D), which on a
 * Mali-G68 made the driver copy the texture and flush the queued GPU work at every upload, most of the pushbuffer
 * thread's time (simpleperf, December 2026). */
#define CSET_BLOCK_VEC4 1024                               /* 16 KB: GL_MAX_UNIFORM_BLOCK_SIZE is at least that */
#define CSET_RING_BYTES (4u << 20)
static float s_csets[CSET_BLOCK_VEC4][4];                  /* the queued draw's sets */
static uint32_t s_cset_n;                                  /* sets in it */
static float s_cset_last[NV2A_VSH_CONSTANTS][4];          /* the last batch's constants */
static int s_cset_last_ok;
static GLuint s_cset_ubo;
static uint32_t s_cset_off, s_cset_align = 256;

static uint32_t vsh_stride(const GlVshProgram *p) { return p->input_count * 4 * sizeof(float) + sizeof(float); }
static _Atomic int s_vsh_enabled = 1;

void mvc2_gpu_vsh_set(int on) { atomic_store(&s_vsh_enabled, on != 0); }
static int gl_program_enabled(void) { return atomic_load(&s_vsh_enabled); }

static int merge_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("MVC2_GL_MERGE"); on = !(e && e[0] == '0'); }
    return on;
}

static GlVshProgram *vsh_program(const Nv2aProgramBatch *b)
{
    const Nv2aVshProgram *vsh = b->program;
    GlVshProgram *p = NULL;
    GLuint vs;
    GLint linked = 0;
    size_t bytes = vsh->count * sizeof *vsh->instructions;
    char *code;

    if (s_vsh_last && s_vsh_generation == vsh->generation && s_vsh_start == vsh->start_slot) return s_vsh_last;
    for (unsigned i = 0; i < s_vsh_n; ++i) {
        GlVshProgram *candidate = &s_vsh_cache[i];
        if (candidate->count == vsh->count && !memcmp(candidate->instructions, vsh->instructions, bytes)) {
            p = candidate;
            break;
        }
    }
    if (p) goto found;
    if (s_vsh_n == MAX_VSH_PROGRAMS) return NULL;
    p = &s_vsh_cache[s_vsh_n++];
    p->count = vsh->count;
    p->input_count = b->input_count;
    memcpy(p->instructions, vsh->instructions, bytes);
    for (unsigned i = 0; i < NV2A_VSH_CONSTANTS; ++i)
        if (vsh->constant_mask[i / 32] & (1u << (i % 32))) { p->slot[i] = (uint8_t)p->n_constants; p->constants[p->n_constants++] = i; }
    for (unsigned i = 0; i < vsh->count; ++i) if (vsh->instructions[i].rel) p->rel = 1;
    p->set_size = p->rel ? NV2A_VSH_CONSTANTS : (p->n_constants ? p->n_constants : 1);
    p->sets = CSET_BLOCK_VEC4 / p->set_size;
    if (s_vsh_verify < 0) s_vsh_verify = getenv("MVC2_GPU_VSH_VERIFY") != NULL;

    code = (char *)malloc(65536);
    if (!code) goto found;
    memcpy(code, GLSL_HDR, sizeof GLSL_HDR - 1);
    if (!mvc2_vsh_glsl(vsh, MVC2_GL_SWAP_RB, s_vsh_verify, p->rel ? NULL : p->slot, p->set_size, p->sets,
                       code + sizeof GLSL_HDR - 1,
                       65536 - sizeof GLSL_HDR + 1)) {
        free(code);
        fprintf(stderr, "[VSHGL] unsupported program with %u instructions\n", vsh->count);
        goto found;
    }
    vs = compile(GL_VERTEX_SHADER, code);
    free(code);
    if (!vs) goto found;
    p->prog = glCreateProgram();
    glAttachShader(p->prog, vs);
    glAttachShader(p->prog, s_fs);
    if (s_vsh_verify) {
        const GLchar *names[] = { "nv_check_pos", "nv_check_color", "nv_check_tex" };
        glTransformFeedbackVaryings(p->prog, 3, names, GL_INTERLEAVED_ATTRIBS);
    }
    glLinkProgram(p->prog);
    glGetProgramiv(p->prog, GL_LINK_STATUS, &linked);
    glDeleteShader(vs);
    if (!linked) {
        char log[1024];
        glGetProgramInfoLog(p->prog, sizeof log, NULL, log);
        fprintf(stderr, "[VSHGL] link failed: %s\n", log);
        glDeleteProgram(p->prog); p->prog = 0;
        goto found;
    }

    p->surf = glGetUniformLocation(p->prog, "u_surf");
    p->pixofs = glGetUniformLocation(p->prog, "u_pixofs");
    p->aa = glGetUniformLocation(p->prog, "u_aa");
    p->uvscale = glGetUniformLocation(p->prog, "u_uvscale");
    p->tdim = glGetUniformLocation(p->prog, "u_tdim");
    p->textured = glGetUniformLocation(p->prog, "u_textured");
    p->afunc = glGetUniformLocation(p->prog, "u_afunc");
    p->aref = glGetUniformLocation(p->prog, "u_aref");
    p->flags = glGetUniformLocation(p->prog, "u_flags");
    glUseProgram(p->prog);
    glUniform1i(glGetUniformLocation(p->prog, "u_tex"), 0);
    {
        GLuint block = glGetUniformBlockIndex(p->prog, "NvConstants");
        if (block != GL_INVALID_INDEX) glUniformBlockBinding(p->prog, block, 0);
    }
    if (!s_vsh_vbo) {
        glGenBuffers(1, &s_vsh_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, s_vsh_vbo);
        glBufferData(GL_ARRAY_BUFFER, VB_BYTES, NULL, GL_STREAM_DRAW);
    }
    if (!s_cset_ubo) {
        GLint a = 0;
        glGenBuffers(1, &s_cset_ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, s_cset_ubo);
        glBufferData(GL_UNIFORM_BUFFER, CSET_RING_BYTES, NULL, GL_STREAM_DRAW);
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &a);
        if (a > 0) s_cset_align = (uint32_t)a;
    }
    glGenVertexArrays(1, &p->vao);
    glBindVertexArray(p->vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vsh_vbo);
    for (unsigned i = 0; i <= b->input_count; ++i) {   /* the inputs, then the constant row */
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, i < b->input_count ? 4 : 1, GL_FLOAT, GL_FALSE, (GLsizei)vsh_stride(p),
                              (void *)(uintptr_t)(i * 4 * sizeof(float)));
    }
    fprintf(stderr, "[VSHGL] program %u compiled: %u instructions, inputs %04X, %u constants\n",
            s_vsh_n, p->count, vsh->input_mask, p->n_constants);

found:
    s_vsh_last = p;
    s_vsh_generation = vsh->generation;
    s_vsh_start = vsh->start_slot;
    return p;
}

/* The set of the queued draw for this batch's constants: the last set when the program's constants are the same as
 * the last batch's, else a new one (-1: the draw has p->sets already; send it first). */
static int vsh_cset(const Nv2aProgramBatch *b, const GlVshProgram *p)
{
    static uint32_t gen;
    int same = 0;
    float (*dst)[4];
    if (s_cset_last_ok) {
        unsigned i;
        if (gen == b->program->constant_generation) same = 1;
        else if (!p->rel) {
            for (i = 0; i < p->n_constants; ++i) {
                unsigned c = p->constants[i];
                if (memcmp(s_cset_last[c], b->program->constants[c], sizeof s_cset_last[0])) break;
            }
            same = i == p->n_constants;
        } else same = !memcmp(s_cset_last, b->program->constants, sizeof s_cset_last);
    }
    gen = b->program->constant_generation;
    if (same && s_cset_n) return (int)s_cset_n - 1;
    if (s_cset_n >= p->sets) return -1;
    if (!same) { memcpy(s_cset_last, b->program->constants, sizeof s_cset_last); s_cset_last_ok = 1; }
    dst = s_csets + (size_t)s_cset_n * p->set_size;
    if (p->rel) memcpy(dst, s_cset_last, sizeof s_cset_last);
    else for (unsigned i = 0; i < p->n_constants; ++i) memcpy(dst[i], s_cset_last[p->constants[i]], sizeof dst[0]);
    return (int)s_cset_n++;
}

/* The queued draw's sets go up into the ring, and its range is bound for the program's block. */
static void vsh_csets_upload(const GlVshProgram *p)
{
    uint32_t block = p->sets * p->set_size * 16u, used = s_cset_n * p->set_size * 16u;
    uint32_t off = (s_cset_off + s_cset_align - 1) / s_cset_align * s_cset_align;
    void *dst;
    glBindBuffer(GL_UNIFORM_BUFFER, s_cset_ubo);
    if (off + block > CSET_RING_BYTES) {          /* round again on fresh storage; draws queued keep theirs */
        glBufferData(GL_UNIFORM_BUFFER, CSET_RING_BYTES, NULL, GL_STREAM_DRAW);
        off = 0;
    }
    if (used) {
        dst = glMapBufferRange(GL_UNIFORM_BUFFER, off, used,
                               GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (dst) { memcpy(dst, s_csets, used); glUnmapBuffer(GL_UNIFORM_BUFFER); }
        else glBufferSubData(GL_UNIFORM_BUFFER, off, used, s_csets);
    }
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, s_cset_ubo, off, block);
    s_cset_off = off + (used ? used : 16u);
    s_cset_n = 0;
}

/* A batch's vertices into the stage at vertex `at`, each followed by its constant row. */
static void vsh_stage_vertices(uint8_t *stage, uint32_t at, const Nv2aProgramBatch *b, const GlVshProgram *p, int row)
{
    uint32_t in = b->input_count * 4 * sizeof(float), stride = vsh_stride(p);
    const uint8_t *src = (const uint8_t *)b->vertices;
    uint8_t *dst = stage + (size_t)at * stride;
    float r = (float)row;
    for (uint32_t v = 0; v < b->count; ++v, src += in, dst += stride) {
        memcpy(dst, src, in);
        memcpy(dst + in, &r, sizeof r);
    }
}

/* Optional transform-feedback check of a few real batches per program, before the viewport and rasterizer.
 * This compares GPU arithmetic with the existing interpreter without changing either renderer's pixels. */
static int check_vsh(GlVshProgram *p, const Nv2aProgramBatch *b)
{
    enum { SAMPLE = 16 };
    const float *actual;
    unsigned n = b->count < SAMPLE ? b->count : SAMPLE, bad = 0;
    size_t stride = b->input_count * 4;
    int row;
    if (!s_vsh_verify || p->verified >= 4) return 1;
    flush_draws();
    s_cset_n = 0;
    row = vsh_cset(b, p);
    vsh_csets_upload(p);
    glUseProgram(p->prog);
    glUniform2f(p->surf, 640, 480);
    glUniform2f(p->aa, 1, 1);
    p->uni.ok = 0;
    glBindVertexArray(p->vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vsh_vbo);
    glBufferData(GL_ARRAY_BUFFER, VB_BYTES, NULL, GL_STREAM_DRAW);
    {
        Nv2aProgramBatch head = *b;
        uint8_t *tmp = (uint8_t *)malloc((size_t)n * vsh_stride(p));
        if (!tmp) return 0;
        head.count = n;
        vsh_stage_vertices(tmp, 0, &head, p, row);
        glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)n * vsh_stride(p)), tmp);
        free(tmp);
    }
    s_vsh_off = (uint32_t)((size_t)n * vsh_stride(p));
    if (!s_vsh_feedback) glGenBuffers(1, &s_vsh_feedback);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, s_vsh_feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, n * 12 * sizeof(float), NULL, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, s_vsh_feedback);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, (GLsizei)n);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    actual = (const float *)glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, n * 12 * sizeof(float), GL_MAP_READ_BIT);
    if (!actual) {
        fprintf(stderr, "[VSHGL] transform feedback failed; using CPU program\n");
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
        return 0;
    }
    for (unsigned i = 0; i < n; ++i) {
        float inputs[NV2A_VSH_INPUTS][4] = {{0}}, expected[12];
        Nv2aVshOutput out;
        const float *src = b->vertices + i * stride;
        for (unsigned a = 0; a < NV2A_VSH_INPUTS; ++a)
            if (b->program->input_mask & (1u << a)) { memcpy(inputs[a], src, 4 * sizeof(float)); src += 4; }
        if (!nv2a_vsh_run((const float (*)[4])inputs, &out)) { ++bad; continue; }
        memcpy(expected, out.pos, 4 * sizeof(float));
        memcpy(expected + 4, out.d0, 4 * sizeof(float));
        memcpy(expected + 8, out.tex[0], 4 * sizeof(float));
        for (unsigned j = 0; j < 12; ++j) {
            float x = expected[j], y = actual[i * 12 + j];
            if (x == y || (isnan(x) && isnan(y))) continue;
            if (isfinite(x) && isfinite(y) && fabsf(x - y) <= 0.0002f + fabsf(x) * 0.00001f) continue;
            if (!bad) fprintf(stderr, "[VSHGL] verify mismatch component %u: CPU %g GPU %g\n", j, x, y);
            ++bad;
        }
    }
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    ++p->verified;
    fprintf(stderr, "[VSHGL] verify program %u, batch %d, %u vertices: %u mismatches\n",
            (unsigned)(p - s_vsh_cache) + 1, p->verified, n, bad);
    return bad == 0;
}

static void flush_program_draws(void)
{
    GlVshProgram *p = s_vsh_pending;
    DrawKey k = s_vsh_key;
    uint32_t n = s_vsh_count, stride, bytes, offset;
    Rt *rt;
    Ds *ds;
    void *dst;
    if (!n) return;
    s_vsh_count = 0;               /* target readbacks may call flush_draws again */
    stride = vsh_stride(p);
    bytes = n * stride;
    rt = get_rt(&k.s);
    ds = get_ds(&k.s, k.r.zeta_va);
    offset = (s_vsh_off + stride - 1) / stride * stride;
    glBindBuffer(GL_ARRAY_BUFFER, s_vsh_vbo);
    if (offset + bytes > VB_BYTES) {
        glBufferData(GL_ARRAY_BUFFER, VB_BYTES, NULL, GL_STREAM_DRAW);
        offset = 0;
    }
    dst = glMapBufferRange(GL_ARRAY_BUFFER, offset, bytes,
                           GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
    if (!dst) { glBufferSubData(GL_ARRAY_BUFFER, offset, bytes, s_vsh_stage); }
    else { memcpy(dst, s_vsh_stage, bytes); glUnmapBuffer(GL_ARRAY_BUFFER); }
    bind_target(rt, ds);
    if (!s_applied_ok || s_applied_ds != (ds != NULL) || memcmp(&s_applied, &k.r, sizeof k.r)) {
        apply_state(&k.r, ds != NULL);
        s_applied = k.r; s_applied_ds = ds != NULL; s_applied_ok = 1;
    }
    if (k.r.cull_enable && (k.r.cull_face == GL_FRONT || k.r.cull_face == GL_BACK || k.r.cull_face == GL_FRONT_AND_BACK)) {
        glEnable(GL_CULL_FACE);
        glCullFace((GLenum)k.r.cull_face);
        glFrontFace(k.r.front_face == 0x901 ? GL_CW : GL_CCW);
        s_gpu_cull = 1;
    } else if (s_gpu_cull) { glDisable(GL_CULL_FACE); s_gpu_cull = 0; }

    vsh_csets_upload(p);
    glUseProgram(p->prog);
    {
        float sw = (float)k.s.width, sh = (float)k.s.height, aref = (float)(k.r.alpha_ref & 0xFF);
        int afunc = k.r.alpha_test_enable ? (GLint)k.r.alpha_func : 0x207;
        if (!p->uni.ok) glUniform1f(p->pixofs, s_pixofs);
        if (!p->uni.ok || sw != p->uni.sw || sh != p->uni.sh) { glUniform2f(p->surf, sw, sh); p->uni.sw = sw; p->uni.sh = sh; }
        if (!p->uni.ok || k.s.aa_sx != p->uni.ax || k.s.aa_sy != p->uni.ay) { glUniform2f(p->aa, (float)k.s.aa_sx, (float)k.s.aa_sy); p->uni.ax = k.s.aa_sx; p->uni.ay = k.s.aa_sy; }
        if (!p->uni.ok || s_vsh_uvscale[0] != p->uni.ux || s_vsh_uvscale[1] != p->uni.uy) { glUniform2fv(p->uvscale, 1, s_vsh_uvscale); p->uni.ux = s_vsh_uvscale[0]; p->uni.uy = s_vsh_uvscale[1]; }
        if (!p->uni.ok || k.tw != p->uni.tw || k.th != p->uni.th) { glUniform2f(p->tdim, k.tw, k.th); p->uni.tw = k.tw; p->uni.th = k.th; }
        if (!p->uni.ok || k.textured != p->uni.textured) { glUniform1i(p->textured, k.textured); p->uni.textured = k.textured; }
        if (!p->uni.ok || afunc != p->uni.afunc) { glUniform1i(p->afunc, afunc); p->uni.afunc = afunc; }
        if (!p->uni.ok || aref != p->uni.aref) { glUniform1f(p->aref, aref); p->uni.aref = aref; }
        if (!p->uni.ok || k.flags != p->uni.flags) { glUniform1i(p->flags, k.flags); p->uni.flags = k.flags; }
        p->uni.ok = 1;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, k.tex);
    glBindSampler(0, k.smp);
    glBindVertexArray(p->vao);
    glDrawArrays(GL_TRIANGLES, (GLint)(offset / stride), (GLsizei)n);
    s_vsh_off = offset + bytes;
    rt->dirty = 1;
    st_draws++;
}

FILE *mvc2_gl_drawlog;

/* Palettes whose draws are skipped: a fighter that a MUGEN character stands in for (mvc2_mugen.c) is not drawn, the
 * MUGEN sprites are. Set by the game thread between frames; read here. */
static volatile uint32_t s_hide_pal[8];
static uint32_t s_mugen_pal[64];   /* the MUGEN stand-ins' palettes (mvc2_mugen.c), at each flip */
static int s_nmugen_pal;
static volatile int s_nhide;
void mvc2_gl_hide_palettes(const uint32_t *pal, int n)
{
    int i;
    if (n > 8) n = 8;
    for (i = 0; i < n; i++) s_hide_pal[i] = pal[i];
    s_nhide = n;
}
static int pal_hidden(const Nv2aTexture *t)
{
    int i;
    if (!t || !t->palette || t->color != 0x0B) return 0;   /* paletted (I8) only: others keep a stale palette (a full-screen copy) */
    for (i = 0; i < s_nhide; i++) if (s_hide_pal[i] == t->palette) return 1;
    for (i = 0; i < s_nmugen_pal; i++) if (s_mugen_pal[i] == t->palette) return 2;
    return 0;
}

/* ---- MUGEN characters' sprites (mvc2_mugen.c) ------------------------------------------------------------------------
 * Drawn where their hidden stand-in's first sprite would have gone (layer 0), so the game's later drawing (sparks, the
 * life bars) stays on top; and on the finished frame at the flip (layer 1, and layer 0 when no stand-in was drawn). */
#include "mvc2_mugen.h"
static GLuint s_mprog, s_mvao, s_mvbo;
static GLint u_msurf;
typedef struct { uint64_t key; GLuint tex; uint32_t used; } MTex;
#define NMTEX 192
static MTex s_mtex[NMTEX];
static int s_mugen_drawn;
static Mvc2MugenQuad s_mq[160];

static const char *k_mvs =
    GLSL_HDR
    "layout(location = 0) in vec2 a_pos; layout(location = 1) in vec2 a_uv;\n"
    "uniform vec2 u_surf; out vec2 v_uv;\n"
    "void main() { gl_Position = vec4(a_pos.x / u_surf.x * 2.0 - 1.0, a_pos.y / u_surf.y * 2.0 - 1.0, 0.0, 1.0); v_uv = a_uv; }\n";
static const char *k_mfs =
    GLSL_HDR
    "uniform sampler2D u_tex; in vec2 v_uv; layout(location = 0) out vec4 o_col;\n"
    "void main() { vec4 c = texture(u_tex, v_uv); if (c.a < 0.5) discard; o_col = c; }\n";

static int mugen_gl_init(void)
{
    GLuint vs, fs;
    GLint ok = 0;
    if (s_mprog) return 1;
    vs = compile(GL_VERTEX_SHADER, k_mvs); fs = compile(GL_FRAGMENT_SHADER, k_mfs);
    if (!vs || !fs) return 0;
    s_mprog = glCreateProgram();
    glAttachShader(s_mprog, vs); glAttachShader(s_mprog, fs);
    glLinkProgram(s_mprog);
    glDeleteShader(vs); glDeleteShader(fs);
    glGetProgramiv(s_mprog, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(s_mprog); s_mprog = 0; return 0; }
    u_msurf = glGetUniformLocation(s_mprog, "u_surf");
    glUseProgram(s_mprog);
    glUniform1i(glGetUniformLocation(s_mprog, "u_tex"), 0);
    glGenVertexArrays(1, &s_mvao);
    glBindVertexArray(s_mvao);
    glGenBuffers(1, &s_mvbo);
    glBindBuffer(GL_ARRAY_BUFFER, s_mvbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(float), NULL, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
    glBindVertexArray(s_vao);
    return 1;
}

static GLuint mugen_tex(const Mvc2MugenQuad *q)
{
    int i, lru = 0;
    uint8_t *rgba;
    for (i = 0; i < NMTEX; i++)
        if (s_mtex[i].tex && s_mtex[i].key == q->key) { s_mtex[i].used = s_frame; return s_mtex[i].tex; }
    for (i = 1; i < NMTEX; i++) if (s_mtex[i].used < s_mtex[lru].used) lru = i;
    if (!(rgba = (uint8_t *)malloc((size_t)q->w * q->h * 4))) return 0;
    for (i = 0; i < q->w * q->h; i++) {
        uint8_t ix = q->px[i];
        const uint8_t *c = q->pal + ix * 3;
        rgba[i * 4 + (MVC2_GL_SWAP_RB ? 2 : 0)] = c[0]; rgba[i * 4 + 1] = c[1]; rgba[i * 4 + (MVC2_GL_SWAP_RB ? 0 : 2)] = c[2];
        rgba[i * 4 + 3] = ix ? 255 : 0;
    }
    if (!s_mtex[lru].tex) glGenTextures(1, &s_mtex[lru].tex);
    glBindTexture(GL_TEXTURE_2D, s_mtex[lru].tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, q->w, q->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(rgba);
    s_mtex[lru].key = q->key; s_mtex[lru].used = s_frame;
    return s_mtex[lru].tex;
}

/* layer's quads into rt, a surface of sw x sh guest pixels */
static void mugen_draw(int layer, Rt *rt, float sw, float sh)
{
    int n = mvc2_mugen_quads(layer, s_mq, 160), i;
    if (!n || !rt || !rt->tex || !mugen_gl_init()) return;
    bind_target(rt, NULL);
    glUseProgram(s_mprog);
    glUniform2f(u_msurf, sw, sh);
    glBindVertexArray(s_mvao);
    glBindBuffer(GL_ARRAY_BUFFER, s_mvbo);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, 0);
    glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_BLEND);
    if (layer == 0) {   /* a SuperPause: what is under the MUGEN character darkened */
        extern int mvc2_mugen_darken(void);
        int dk = mvc2_mugen_darken();
        static GLuint black;
        if (dk > 0) {
            static const float full[24] = { 0, 0, 0, 0,  1e5f, 0, 1, 0,  1e5f, 1e5f, 1, 1,  0, 0, 0, 0,  1e5f, 1e5f, 1, 1,  0, 1e5f, 0, 1 };
            if (!black) {
                static const uint8_t px[4] = { 0, 0, 0, 255 };
                glGenTextures(1, &black);
                glBindTexture(GL_TEXTURE_2D, black);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            }
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof full, full);
            glBindTexture(GL_TEXTURE_2D, black);
            glBlendEquation(GL_FUNC_ADD);
            glBlendColor(0, 0, 0, 1.0f - dk / 255.0f);
            glBlendFunc(GL_ZERO, GL_CONSTANT_ALPHA);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }
    for (i = 0; i < n; i++) {
        const Mvc2MugenQuad *q = &s_mq[i];
        static const int ord[6] = { 0, 1, 2, 0, 2, 3 };
        static const float uu[4] = { 0, 1, 1, 0 }, vv[4] = { 0, 0, 1, 1 };
        float v[24];
        int k;
        GLuint t = mugen_tex(q);
        if (!t) continue;
        for (k = 0; k < 6; k++) { v[k * 4] = q->x[ord[k]]; v[k * 4 + 1] = q->y[ord[k]]; v[k * 4 + 2] = uu[ord[k]]; v[k * 4 + 3] = vv[ord[k]]; }
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
        glBindTexture(GL_TEXTURE_2D, t);
        if (q->trans == 1) { glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_ONE, GL_ONE); }
        else if (q->trans == 2) { glBlendEquation(GL_FUNC_REVERSE_SUBTRACT); glBlendFunc(GL_ONE, GL_ONE); }
        else if (q->trans == 3) {
            float a = q->alpha_src / 256.0f, d = q->alpha_dst / 256.0f;
            glBlendEquation(GL_FUNC_ADD);
            glBlendColor(a, a, a, d);
            glBlendFunc(GL_CONSTANT_COLOR, GL_CONSTANT_ALPHA);
        } else { glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_ONE, GL_ZERO); }
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    glBlendEquation(GL_FUNC_ADD);
    glBindVertexArray(s_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    rt->dirty = 1;
    s_applied_ok = 0;
}

/* a stand-in's sprite: the MUGEN character instead, the first time in a frame */
static void mugen_at_standin(const Nv2aSurface *s)
{
    if (s_mugen_drawn) return;
    s_mugen_drawn = 1;
    flush_draws();
    mugen_draw(0, get_rt(s), (float)s->width, (float)s->height);
}

static int gl_draw_program(const Nv2aSurface *s, const Nv2aProgramBatch *b)
{
    GlVshProgram *p;
    DrawKey k;
    uint32_t stride = b->input_count * 4 * sizeof(float) + sizeof(float);
    size_t bytes = (size_t)b->count * stride;
    double t0 = now_ms();
    int row;
    if (mvc2_gl_drawlog) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        uint32_t vi, st = b->input_count * 4;
        for (vi = 0; vi < b->count && st; vi++) {
            const float *v = b->vertices + (size_t)vi * st;
            if (v[0] < x0) x0 = v[0]; if (v[0] > x1) x1 = v[0]; if (v[1] < y0) y0 = v[1]; if (v[1] > y1) y1 = v[1];
        }
        fprintf(mvc2_gl_drawlog, "prog n%u tex %08X %ux%u fmt %02X pal %08X in %.1f,%.1f-%.1f,%.1f\n", b->count,
                b->texture ? b->texture->offset : 0, b->texture ? b->texture->width : 0, b->texture ? b->texture->height : 0,
                b->texture ? b->texture->color : 0, b->texture ? b->texture->palette : 0, x0, y0, x1, y1);
        if (getenv("MVC2_GL_DRAWLOG_ATTR")) {   /* each input's range, component by component */
            uint32_t a, c;
            for (a = 1; a < b->input_count && a < 8; a++) {
                fprintf(mvc2_gl_drawlog, "   in%u", a);
                for (c = 0; c < 4; c++) {
                    float lo = 1e9f, hi = -1e9f;
                    for (vi = 0; vi < b->count; vi++) { float f = b->vertices[(size_t)vi * st + a * 4 + c]; if (f < lo) lo = f; if (f > hi) hi = f; }
                    fprintf(mvc2_gl_drawlog, " %.3f..%.3f", lo, hi);
                }
                fprintf(mvc2_gl_drawlog, "\n");
            }
        }
    }
    if (b->texture && b->texture->offset == MVC2_MUGEN_GRID_TEX && b->count && b->input_count >= 3) {
        /* a select grid cell: its screen box, from the program run here on its vertices (the interpreter's state is this
         * draw's), and its tile, from its first texture coordinate (input 2) */
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        uint32_t vi, st = b->input_count * 4, a;
        for (vi = 0; vi < b->count && vi < 6; vi++) {
            float in[NV2A_VSH_INPUTS][4] = {{0}};
            const float *src = b->vertices + (size_t)vi * st;
            Nv2aVshOutput o;
            for (a = 0; a < NV2A_VSH_INPUTS; a++)
                if (b->program->input_mask & (1u << a)) { memcpy(in[a], src, 4 * sizeof(float)); src += 4; }
            if (!nv2a_vsh_run((const float (*)[4])in, &o)) break;
            if (o.pos[0] < x0) x0 = o.pos[0]; if (o.pos[0] > x1) x1 = o.pos[0];
            if (o.pos[1] < y0) y0 = o.pos[1]; if (o.pos[1] > y1) y1 = o.pos[1];
        }
        if (vi) mvc2_mugen_grid_cell((int)(b->vertices[8] * 8.0f), (int)(b->vertices[9] * 8.0f), x0, y0, x1, y1);
    }
    if ((row = pal_hidden(b->texture)) != 0) { if (row == 2 && gl_ready()) mugen_at_standin(s); return 1; }
    if (!gl_ready() || !bytes || bytes > VB_BYTES) { ++st_vsh_fallbacks; return 0; }
    if (!s_vsh_stage && !(s_vsh_stage = (uint8_t *)malloc(VB_BYTES))) { ++st_vsh_fallbacks; return 0; }
    p = vsh_program(b);
    if (!p || !p->prog) { ++st_vsh_fallbacks; return 0; }
    if (!check_vsh(p, b)) { glDeleteProgram(p->prog); p->prog = 0; ++st_vsh_fallbacks; return 0; }
    if (s_pn) flush_draws();

    memset(&k, 0, sizeof k);
    k.s = *s; k.r = *b->state;
    k.tex = s_white; k.tw = k.th = 1.0f;
    if (b->texture) {
        k.tex = get_tex(b->texture);
        k.smp = get_sampler(b->texture);
        k.textured = k.tex != s_white;
        k.flags = (s_noalpha ? 1 : 0) | ((b->texture->use_mask & 1) ? 0 : 2) | ((b->texture->use_mask & 2) ? 0 : 4);
        k.tw = (float)b->texture->width; k.th = (float)b->texture->height;
    }
    if (s_vsh_count && s_vsh_pending == p && merge_on() && !memcmp(&k, &s_vsh_key, sizeof k)
            && !memcmp(b->uv_scale, s_vsh_uvscale, sizeof s_vsh_uvscale)
            && (size_t)s_vsh_count * stride + bytes <= VB_BYTES && (row = vsh_cset(b, p)) >= 0) {
        ++st_merged;
    } else {
        if (s_vsh_count) flush_draws();
        s_cset_n = 0;                             /* a new draw: its own rows */
        row = vsh_cset(b, p);
        s_vsh_pending = p;
        s_vsh_key = k;
        memcpy(s_vsh_uvscale, b->uv_scale, sizeof s_vsh_uvscale);
    }
    vsh_stage_vertices(s_vsh_stage, s_vsh_count, b, p, row);
    s_vsh_count += b->count;
    ++st_vsh_batches;
    st_vsh_vertices += b->count;
    if (!merge_on()) flush_draws();
    st_draw += now_ms() - t0;
    return 1;
}

static void flush_draws(void)
{
    DrawKey k;
    uint32_t n = s_pn, bytes;
    Rt *rt;
    Ds *ds;
    Nv2aVertex *dst;
    if (s_vsh_count) flush_program_draws();
    if (!n) return;
    s_pn = 0;                        /* first: get_rt below may read a surface back, which flushes */
    k = s_pk;
    rt = get_rt(&k.s);
    ds = get_ds(&k.s, k.r.zeta_va);
    bytes = n * (uint32_t)sizeof(Nv2aVertex);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    if (s_vb_off + bytes > VB_BYTES) {
        glBufferData(GL_ARRAY_BUFFER, VB_BYTES, NULL, GL_STREAM_DRAW);      /* orphan: a fresh buffer, no wait */
        s_vb_off = 0;
    }
    dst = (Nv2aVertex *)glMapBufferRange(GL_ARRAY_BUFFER, s_vb_off, bytes,
                                         GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
    if (!dst) return;
    memcpy(dst, s_stage, bytes);
    glUnmapBuffer(GL_ARRAY_BUFFER);

    bind_target(rt, ds);
    if (s_gpu_cull) { glDisable(GL_CULL_FACE); s_gpu_cull = 0; }
    if (!s_applied_ok || s_applied_ds != (ds != NULL) || memcmp(&s_applied, &k.r, sizeof k.r)) {
        apply_state(&k.r, ds != NULL);
        s_applied = k.r; s_applied_ds = ds != NULL; s_applied_ok = 1;
    }
    glUseProgram(s_prog);
    {
        float sw = (float)k.s.width, sh = (float)k.s.height, aref = (float)(k.r.alpha_ref & 0xFF);
        int afunc = k.r.alpha_test_enable ? (GLint)k.r.alpha_func : 0x207;
        if (!s_uni.ok) glUniform1f(u_pixofs, s_pixofs);
        if (!s_uni.ok || sw != s_uni.sw || sh != s_uni.sh) { glUniform2f(u_surf, sw, sh); s_uni.sw = sw; s_uni.sh = sh; }
        if (!s_uni.ok || k.tw != s_uni.tw || k.th != s_uni.th) { glUniform2f(u_tdim, k.tw, k.th); s_uni.tw = k.tw; s_uni.th = k.th; }
        if (!s_uni.ok || k.textured != s_uni.textured) { glUniform1i(u_textured, k.textured); s_uni.textured = k.textured; }
        if (!s_uni.ok || afunc != s_uni.afunc) { glUniform1i(u_afunc, afunc); s_uni.afunc = afunc; }
        if (!s_uni.ok || aref != s_uni.aref) { glUniform1f(u_aref, aref); s_uni.aref = aref; }
        if (!s_uni.ok || k.flags != s_uni.flags) { glUniform1i(u_flags, k.flags); s_uni.flags = k.flags; }
        s_uni.ok = 1;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, k.tex);
    glBindSampler(0, k.smp);
    glBindVertexArray(s_vao);
    glDrawArrays(GL_TRIANGLES, (GLint)(s_vb_off / sizeof(Nv2aVertex)), (GLsizei)n);
    s_vb_off += bytes;
    rt->dirty = 1;
    st_draws++;
}

static void gl_draw(const Nv2aSurface *s, const Nv2aBatch *b)
{
    const Nv2aRenderState *r = b->state;
    Nv2aVertex *dst;
    uint32_t i, kept = 0;
    DrawKey k;
    double t0 = now_ms();

    if (!gl_ready() || !b->count) return;
    {   /* MVC2_GL_DRAWLOG=<path>: when <path>.req exists, one frame's draws (texture, palette, box) go to <path> */
        extern FILE *mvc2_gl_drawlog;
        if (mvc2_gl_drawlog) {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            for (i = 0; i < b->count; i++) {
                const Nv2aVertex *v = &b->vertices[i];
                if (v->x < x0) x0 = v->x; if (v->x > x1) x1 = v->x; if (v->y < y0) y0 = v->y; if (v->y > y1) y1 = v->y;
            }
            fprintf(mvc2_gl_drawlog, "draw n%u tex %08X %ux%u fmt %02X pal %08X box %.0f,%.0f-%.0f,%.0f z %.3f\n", b->count,
                    b->texture ? b->texture->offset : 0, b->texture ? b->texture->width : 0, b->texture ? b->texture->height : 0,
                    b->texture ? b->texture->color : 0, b->texture ? b->texture->palette : 0, x0, y0, x1, y1, b->vertices[0].z);
        }
    }
    if (b->texture && b->texture->offset == MVC2_MUGEN_GRID_TEX) {   /* a select grid cell: its tile and box */
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (i = 0; i < b->count; i++) {
            const Nv2aVertex *v = &b->vertices[i];
            if (v->x < x0) x0 = v->x; if (v->x > x1) x1 = v->x; if (v->y < y0) y0 = v->y; if (v->y > y1) y1 = v->y;
        }
        mvc2_mugen_grid_cell((int)(b->vertices[0].u / 64.0f), (int)(b->vertices[0].v / 64.0f), x0, y0, x1, y1);
    }
    { int h = pal_hidden(b->texture); if (h) { if (h == 2 && gl_ready()) mugen_at_standin(s); return; } }
    if (s_vsh_count) flush_draws();
    if (b->count > STAGE_VERTS) return;
    if (!s_stage && !(s_stage = (Nv2aVertex *)malloc(VB_BYTES))) return;
    if (s_pn + b->count > STAGE_VERTS) flush_draws();
    dst = s_stage + s_pn;            /* after the queued draw: kept there if it merges */
    for (i = 0; i + 2 < b->count; i += 3) {
        const Nv2aVertex *v = &b->vertices[i];
        float area;
        if (!(v[0].rhw > 0 && v[1].rhw > 0 && v[2].rhw > 0)) continue;
        area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[1].y - v[0].y) * (v[2].x - v[0].x);
        if (!(fabsf(area) > 0.0f) || !isfinite(area)) continue;
        if (r->cull_enable) {
            int front = is_front(area, r->front_face);
            if ((r->cull_face == 0x405 && !front) || (r->cull_face == 0x404 && front) || r->cull_face == 0x408) continue;
        }
        dst[kept] = v[0]; dst[kept + 1] = v[1]; dst[kept + 2] = v[2];
        kept += 3;
    }
    if (!kept) return;

    memset(&k, 0, sizeof k);         /* padding included: keys are compared with memcmp */
    k.s = *s;
    k.r = *r;
    k.tex = s_white;
    k.tw = k.th = 1.0f;
    if (b->texture) {
        uint32_t pn = s_pn;
        k.tex = get_tex(b->texture);           /* an upload flushes the queue first (see get_tex) */
        if (s_pn != pn) memmove(s_stage + s_pn, dst, (size_t)kept * sizeof *dst), dst = s_stage + s_pn;
        k.smp = get_sampler(b->texture);
        k.textured = k.tex != s_white;
        k.flags = (s_noalpha ? 1 : 0) | ((b->texture->use_mask & 1) ? 0 : 2) | ((b->texture->use_mask & 2) ? 0 : 4);
        k.tw = (float)b->texture->width; k.th = (float)b->texture->height;
    }
    if (s_pn && merge_on() && !memcmp(&k, &s_pk, sizeof k)) {
        s_pn += kept;                /* the queued draw grows: its vertices are already in place */
        st_merged++;
    } else {
        if (s_pn) {
            flush_draws();           /* s_pn is 0 after it */
            memmove(s_stage, dst, (size_t)kept * sizeof *dst);
        }
        s_pk = k;
        s_pn = kept;
        if (!merge_on()) flush_draws();
    }
    st_draw += now_ms() - t0;
}

/* Every surface drawn since the last flip, into guest memory, where the window and the game read it. */
/* RGBA rows, tightly packed (w * 4 bytes each), into a guest surface of bpp 4 (as they are) or 2 (R5G6B5). */
static void copy_to_guest(const uint8_t *src, uint32_t w, uint32_t h, uint32_t va, uint32_t pitch, uint32_t bpp)
{
    uint8_t *mem = (uint8_t *)xbox_GetMemoryOffset();
    uint32_t x, y;
    if (!tex_range_ok(va, pitch * h)) return;
    for (y = 0; y < h; y++) {
        const uint8_t *row = src + (size_t)y * w * 4;
        if (bpp == 4) {
            memcpy(mem + va + (size_t)y * pitch, row, (size_t)w * 4);
        } else {
            const uint32_t *s32 = (const uint32_t *)row;
            uint16_t *d = (uint16_t *)(mem + va + (size_t)y * pitch);
            for (x = 0; x < w; x++) {
                uint32_t c = s32[x];
                d[x] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
            }
        }
    }
}

static void readback(Rt *rt)
{
    uint8_t *mem = (uint8_t *)xbox_GetMemoryOffset();
    flush_draws();
    size_t bytes = (size_t)rt->w * rt->h * 4;
    uint32_t x, y;
    if (!tex_range_ok(rt->va, rt->pitch * rt->h)) { rt->dirty = 0; return; }
    bind_read_1x(rt);
    if (rt->bpp == 4 && rt->pitch >= rt->w * 4 && (rt->pitch & 3) == 0) {
        glPixelStorei(GL_PACK_ROW_LENGTH, (GLint)(rt->pitch / 4));
        glReadPixels(0, 0, (GLsizei)rt->w, (GLsizei)rt->h, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, mem + rt->va);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    } else if (rt->bpp == 2 && rt->pitch >= rt->w * 2) {
        if (bytes > s_rb_cap) { free(s_rb_buf); s_rb_buf = (uint8_t *)malloc(bytes); s_rb_cap = s_rb_buf ? bytes : 0; }
        if (!s_rb_buf) return;
        glReadPixels(0, 0, (GLsizei)rt->w, (GLsizei)rt->h, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, s_rb_buf);
        for (y = 0; y < rt->h; y++) {
            const uint32_t *src = (const uint32_t *)(s_rb_buf + (size_t)y * rt->w * 4);
            uint16_t *d = (uint16_t *)(mem + rt->va + (size_t)y * rt->pitch);
            for (x = 0; x < rt->w; x++) {
                uint32_t c = src[x];
                d[x] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
            }
        }
    }
    rt->dirty = 0;
}

/* The frame on screen, without waiting for the GPU: glReadPixels into a pixel buffer object starts the copy and
 * returns, and the buffer is read at the next flip, when the GPU finished that frame long ago. A synchronous
 * glReadPixels waited for every draw queued in the frame, about 5 ms a frame on a Mali-G68 and the main reason
 * the executor fell behind. The cost is one frame of delay on screen: at each flip the window gets the frame
 * before. MVC2_GL_ASYNC_READBACK=0 reads synchronously, as before. */
static GLuint s_pbo[2];
static struct { uint32_t w, h, valid; } s_pend[2];
static int s_pbo_n;

static int async_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("MVC2_GL_ASYNC_READBACK"); on = !(e && e[0] == '0'); }
    return on;
}

static int readback_async(Rt *rt)
{
    int cur = s_pbo_n & 1, prev = cur ^ 1;
    uint32_t fw = SC(rt->w), fh = SC(rt->h);   /* scaled: the window takes it at its own size */
    size_t bytes = (size_t)fw * fh * 4;
    if (s_pct == 100 && (!async_on() || (rt->bpp != 4 && rt->bpp != 2) || rt->pitch < rt->w * rt->bpp)) return 0;
    if (!s_pbo[0]) glGenBuffers(2, s_pbo);
    /* Start this frame's copy. */
    bind_target(rt, NULL);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[cur]);
    glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)bytes, NULL, GL_STREAM_READ);   /* orphans what it held */
    glReadPixels(0, 0, (GLsizei)fw, (GLsizei)fh, GL_FMT_PIXELS, GL_UNSIGNED_BYTE, (void *)0);
    s_pend[cur].w = fw; s_pend[cur].h = fh; s_pend[cur].valid = 1;
    glFlush();                                  /* the GPU starts on the frame now, not at the next sync */
    /* The previous frame's copy, into the surface the window shows now. */
    if (s_pend[prev].valid && s_pend[prev].w == fw && s_pend[prev].h == fh) {
        const void *p;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[prev]);
        p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
        if (p) {
            extern void xbox_FramebufferWindowPresentRGBA(const uint8_t *px, uint32_t w, uint32_t h);
            if (s_pct != 100) xbox_FramebufferWindowPresentRGBA((const uint8_t *)p, fw, fh);
            else copy_to_guest((const uint8_t *)p, rt->w, rt->h, rt->va, rt->pitch, rt->bpp);
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }
    s_pend[prev].valid = 0;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s_pbo_n++;
    rt->dirty = 0;
    return 1;
}

/* Which surfaces go back to guest memory at a flip. Only the one on screen is needed there: the window copies it
 * from guest memory. A surface the game draws into and then samples (MvC2 composes each frame through one at
 * 0x82100000) is sampled as the live texture (get_tex), so copying it back every frame, a stalling glReadPixels of
 * 1.2 MB, bought nothing; it stays dirty and goes back when the cache lets it go (get_rt). MVC2_GL_READBACK=all
 * copies every drawn surface at each flip, as before. */
extern volatile uint32_t g_nv2a_flip_va;
static int readback_all(void)
{
    static int all = -1;
    if (all < 0) { const char *e = getenv("MVC2_GL_READBACK"); all = e && !strcmp(e, "all"); }
    return all;
}

static void gl_flip(void)
{
    int i;
    double t0 = now_ms();
    if (!gl_ready()) return;
    flush_draws();
    if (s_pct_req != s_pct) {
        extern volatile int xbox_fb_backend_presents;
        for (i = 0; i < MAX_RT; i++) if (s_rt[i].tex) { glDeleteTextures(1, &s_rt[i].tex); s_rt[i].tex = 0; s_rt[i].dirty = 0; }
        for (i = 0; i < MAX_DS; i++) if (s_ds[i].rb) { glDeleteRenderbuffers(1, &s_ds[i].rb); s_ds[i].rb = 0; }
        s_bound_color = s_bound_ds = 0;
        s_pend[0].valid = s_pend[1].valid = 0;
        s_pct = s_pct_req;
        xbox_fb_backend_presents = s_pct != 100;
        fprintf(stderr, "[GPUGL] render resolution %u%%\n", s_pct);
    }
    s_frame++; s_tick++;
    {   /* MVC2_GL_DRAWLOG (see gl_draw) */
        extern FILE *mvc2_gl_drawlog;
        static const char *path; static int checked;
        char req[512];
        FILE *rf;
        if (!checked) { checked = 1; path = getenv("MVC2_GL_DRAWLOG"); }
        if (mvc2_gl_drawlog) { fclose(mvc2_gl_drawlog); mvc2_gl_drawlog = NULL; }
        {   /* MVC2_GL_HIDEPAL=<file>: hex palette addresses to hide, read again whenever the file changes (tests) */
            static const char *hp; static int hc; static long last;
            FILE *hf;
            if (!hc) { hc = 1; hp = getenv("MVC2_GL_HIDEPAL"); }
            if (hp && (hf = fopen(hp, "rb")) != NULL) {
                uint32_t v[8]; int n = 0; long sz;
                fseek(hf, 0, SEEK_END); sz = ftell(hf); fseek(hf, 0, SEEK_SET);
                if (sz != last) { while (n < 8 && fscanf(hf, "%x", &v[n]) == 1) n++; mvc2_gl_hide_palettes(v, n); last = sz; }
                fclose(hf);
            }
        }
        if (path) {
            snprintf(req, sizeof req, "%s.req", path);
            if ((rf = fopen(req, "rb")) != NULL) { fclose(rf); remove(req); mvc2_gl_drawlog = fopen(path, "w"); }
        }
    }
    for (i = 0; i < MAX_RT; i++)   /* MUGEN characters (mvc2_mugen.c) */
        if (s_rt[i].tex && s_rt[i].va == g_nv2a_flip_va && s_rt[i].bpp == 4) {
            mugen_draw(1, &s_rt[i], (float)s_rt[i].w, (float)s_rt[i].h);
            break;
        }
    s_mugen_drawn = 0;
    s_nmugen_pal = mvc2_mugen_hidden_palettes(s_mugen_pal, 64);
    for (i = 0; i < MAX_RT; i++)
        if (s_rt[i].tex && s_rt[i].dirty && (readback_all() || s_rt[i].va == g_nv2a_flip_va)) {
            if (s_rt[i].va == g_nv2a_flip_va && readback_async(&s_rt[i])) { st_rbs++; continue; }
            readback(&s_rt[i]); st_rbs++; }
    {   /* MVC2_SHOT=<path>: when <path>.req exists, the frame on screen goes to <path>.ppm and the request is removed
         * (a bring-up tool, as RECOMP_PRESENT_SHOT is on Windows) */
        static const char *shot = NULL; static int checked;
        char req[512], out[512];
        if (!checked) { checked = 1; shot = getenv("MVC2_SHOT"); }
        if (shot) {
            snprintf(req, sizeof req, "%s.req", shot);
            FILE *rf = fopen(req, "rb");
            if (rf) {
                char tag[64] = "";   /* the request's text, if any: added to the name (several shots, tests) */
                if (!fgets(tag, sizeof tag, rf)) tag[0] = 0;
                tag[strcspn(tag, "\r\n/\\")] = 0;
                fclose(rf);
                for (i = 0; i < MAX_RT; i++)
                    if (s_rt[i].tex && s_rt[i].va == g_nv2a_flip_va && s_rt[i].bpp == 4) {
                        const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset() + s_rt[i].va;
                        FILE *f;
                        uint32_t x, y;
                        if (s_rt[i].dirty) readback(&s_rt[i]);   /* never over memory the game has since reused */
                        snprintf(out, sizeof out, "%s%s.ppm", shot, tag);
                        if ((f = fopen(out, "wb")) != NULL) {
                            fprintf(f, "P6\n%u %u\n255\n", s_rt[i].w, s_rt[i].h);
                            for (y = 0; y < s_rt[i].h; y++)
                                for (x = 0; x < s_rt[i].w; x++) {
                                    const uint8_t *p = mem + y * s_rt[i].pitch + x * 4;   /* B G R A */
                                    fputc(p[2], f); fputc(p[1], f); fputc(p[0], f);
                                }
                            fclose(f);
                        }
                        break;
                    }
                remove(req);
            }
        }
    }
    st_flips++;
    st_flip += now_ms() - t0;
    stats_tick();
    {   /* the launcher menu holds the game here while it is up (mvc2_menu_sdl.c) */
        extern void mvc2_overlay_flip_wait(void);
        mvc2_overlay_flip_wait();
    }
}

static const Nv2aBackend s_backend = { gl_clear, gl_draw, gl_flip, gl_draw_program, gl_program_enabled };

/* ---- what the rest of the game asks of a render back end ----------------------------------------------------------- */

int mvc2_pack_count(void) { return 0; }
void mvc2_pack_rescan(void) { }
uint32_t mvc2_gpu_flips(void) { return s_frame; }
void mvc2_frame_grab_request(void) { }
int mvc2_frame_grab_get(uint32_t *out, int *w, int *h) { (void)out; (void)w; (void)h; return 0; }
/* The launcher menu's render resolution, percent of the guest's: 25-100. */
void mvc2_render_percent(int pct)
{
    s_pct_req = pct < 25 ? 25u : pct > 100 ? 100u : (uint32_t)pct;
}

void mvc2_video_request(int scale, int hires, int sprite_filter, int smooth, int sharpen)
{
    (void)scale; (void)hires; (void)sprite_filter; (void)smooth; (void)sharpen;
}
void mvc2_gpu_state_after_load(void)
{
    int i;
    for (i = 0; i < MAX_RT; i++) s_rt[i].dirty = 0;
    for (i = 0; i < MAX_TEX; i++) s_tx[i].vframe = 0;
    s_pend[0].valid = s_pend[1].valid = 0;
}

void mvc2_gpu_backend_install(void)
{
    const char *e = getenv("RECOMP_GPU");
    if (e && e[0] == '0') { fprintf(stderr, "[GPUGL] disabled (RECOMP_GPU=0): CPU rasteriser\n"); return; }
    if (!gl_init()) {
        s_failed = 1;
        fprintf(stderr, "[GPUGL] OpenGL init failed, using CPU rasteriser\n");
        return;
    }
    ctx_release();                  /* the executor's thread takes it */
    nv2a_backend_register(&s_backend);
    fprintf(stderr, "[GPUGL] OpenGL NV2A back end registered\n");
}
