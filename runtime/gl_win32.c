#define _CRT_SECURE_NO_WARNINGS
#include "runtime/gl_win32.h"
#include "runtime/audio_win32.h"
#include "runtime/alloc.h"
#include "runtime/mem.h"
#include "runtime/resolution.h"
#include "runtime/video.h"
#include "runtime/pc_ui.h"
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Minimal EGL / GLES2 types & constants ---- */
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLSurface;
typedef void *EGLContext;
typedef unsigned int EGLBoolean;
typedef int EGLint;

#define EGL_FALSE 0
#define EGL_TRUE  1
#define EGL_NONE  0x3038
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_DEPTH_SIZE 0x3025
#define EGL_STENCIL_SIZE 0x3026
#define EGL_SURFACE_TYPE 0x3033
#define EGL_WINDOW_BIT 0x0004
#define EGL_PBUFFER_BIT 0x0001
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_CONTEXT_CLIENT_VERSION 0x3098

#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RENDERBUFFER_WIDTH 0x8D42
#define GL_RENDERBUFFER_HEIGHT 0x8D43
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_STENCIL_ATTACHMENT 0x8D20
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_FLOAT 0x1406
#define GL_TRIANGLE_STRIP 0x0005
#define GL_RGBA8_OES 0x8058
#define GL_DEPTH24_STENCIL8_OES 0x88F0
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_MAX_SAMPLES_ANGLE 0x8D57
#define GL_READ_FRAMEBUFFER_ANGLE 0x8CA8
#define GL_DRAW_FRAMEBUFFER_ANGLE 0x8CA9
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_SCISSOR_TEST 0x0C11
#define GL_DEPTH_TEST 0x0B71
#define GL_STENCIL_TEST 0x0B90
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_COLOR_CLEAR_VALUE 0x0C22
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_MAX_RENDERBUFFER_SIZE 0x84E8
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#define GL_RENDERBUFFER_BINDING 0x8CA7
#define GL_TEXTURE_BINDING_2D 0x8069
#define GL_ACTIVE_TEXTURE 0x84E0
#define GL_VIEWPORT 0x0BA2
#define GL_SCISSOR_BOX 0x0C10
#define GL_COLOR_WRITEMASK 0x0C23
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED 0x8622
#define GL_VERTEX_ATTRIB_ARRAY_SIZE 0x8623
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE 0x8624
#define GL_VERTEX_ATTRIB_ARRAY_TYPE 0x8625
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED 0x886A
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING 0x889F
#define GL_VERTEX_ATTRIB_ARRAY_POINTER 0x8645

/* IMG PVRTC compressed formats */
#define GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG  0x8C00
#define GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG  0x8C01
#define GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG 0x8C02
#define GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG 0x8C03

#define GL_RGB 0x1907u
#define GL_BGR_EXT 0x80E0u
#define GL_BGRA_EXT 0x80E1u
#define GL_UNPACK_ALIGNMENT 0x0CF5u
#define GL_TEXTURE_MAX_ANISOTROPY_EXT     0x84FEu
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FFu

static int32_t g_unpack_alignment = 4;

static int g_cfg_w = ASPHALT6_DEFAULT_W;
static int g_cfg_h = ASPHALT6_DEFAULT_H;
static int g_guest_w = ASPHALT6_GUEST_W;
static int g_guest_h = ASPHALT6_GUEST_H;
static int g_guest_vp_set = 0;
static int g_cur_rb_w = ASPHALT6_GUEST_W;
static int g_cur_rb_h = ASPHALT6_GUEST_H;
static volatile int g_fbo_dirty = 0;
static int g_headless = 0;
static int g_max_frames = 0;
static int g_capture_step = 30;
static char g_capture_dir[MAX_PATH] = {0};
static int g_start_fullscreen = 0;
static int g_fullscreen = 0;
static WINDOWPLACEMENT g_prev_wp = {0};
static float g_max_aniso = 1.0f;
static int32_t g_guest_vp[4] = { 0, 0, ASPHALT6_GUEST_W, ASPHALT6_GUEST_H };
static int32_t g_guest_sc[4] = { 0, 0, ASPHALT6_GUEST_W, ASPHALT6_GUEST_H };
static int g_guest_sc_set = 0;

/* Keep the virtual UIKit/GL logical surface in sync with the active display aspect.
 * The engine derives its landscape canvas (portrait H x W) from EAGLView bounds /
 * drawable size; for 16:9 this becomes 1366x768 instead of the 4:3 iPad 1024x768,
 * so 2D/3D render natively in 16:9 with no horizontal stretch and no cropping. */
static void update_guest_logical_size(void) {
    int vw = res_vp_width();
    int vh = res_vp_height();
    if (vw <= 0 || vh <= 0) return;
    double aspect = (double)vw / (double)vh;
    int gh = (int)((double)ASPHALT6_GUEST_W * aspect + 0.999);
    if (gh < ASPHALT6_GUEST_W) gh = ASPHALT6_GUEST_W;
    if (gh > 4096) gh = 4096;
    g_guest_w = ASPHALT6_GUEST_W;
    g_guest_h = gh;
    if (!g_guest_vp_set) {
        g_guest_vp[0] = 0; g_guest_vp[1] = 0; g_guest_vp[2] = g_guest_w; g_guest_vp[3] = g_guest_h;
        g_guest_sc[0] = 0; g_guest_sc[1] = 0; g_guest_sc[2] = g_guest_w; g_guest_sc[3] = g_guest_h;
    }
}

static HWND g_hwnd = NULL;
static HMODULE g_egl_mod = NULL;
static HMODULE g_gles_mod = NULL;
static EGLDisplay g_egl_dpy = NULL;
static EGLConfig g_egl_cfg = NULL;
static EGLSurface g_egl_surf = NULL;
static EGLContext g_egl_ctx = NULL;
static uint32_t g_frame_count = 0;

static int g_should_quit = 0;
static uint8_t g_shader_ref[4096];
static uint8_t g_prog_ref[4096];
static int g_mouse_down = 0;

/* Offscreen iPad portrait FBO + MSAA resolve + upright desktop blit resources */
static uint32_t g_virt_fbo = 0;
static uint32_t g_virt_tex = 0;
static uint32_t g_virt_ds_rbo = 0;
static uint32_t g_virt_msaa_fbo = 0;
static uint32_t g_virt_msaa_color_rbo = 0;
static uint32_t g_virt_msaa_ds_rbo = 0;
static int      g_msaa_samples = 0;
static uint32_t g_blit_prog = 0;
static uint32_t g_blit_vbo = 0;
static int32_t  g_blit_tex_loc = -1;
static int32_t  g_blit_texel_loc = -1;
static int32_t  g_blit_sstap_loc = -1;
static uint32_t g_pe_copy_prog = 0;
static uint32_t g_pe_copy_vbo = 0;
static uint32_t g_pe_snap_vbo = 0;
static int32_t  g_pe_copy_tex_loc = -1;
static int32_t  g_pe_copy_rect_loc = -1;
static int32_t  g_pe_copy_texel_loc = -1;
static int32_t  g_pe_copy_foot_loc = -1;

static inline uint32_t virt_draw_fbo(void) {
    return g_virt_msaa_fbo ? g_virt_msaa_fbo : g_virt_fbo;
}

/* Screen FBO/RBO virtualization */
static uint32_t g_bound_fbo = 0;
static uint32_t g_bound_rbo = 0;
static uint32_t g_screen_rbo = 0;
static uint32_t g_screen_fbo = 0;
static uint32_t g_depth_rbo = 0;

/* Buffer size + mapBufferOES bounce tracking */
#define MAX_TRACKED_BUFS 4096
static uint32_t g_buf_sizes[MAX_TRACKED_BUFS];
static uint32_t g_bound_vbo = 0;
static uint32_t g_bound_ibo = 0;
static uint32_t g_mapped_vbo_va = 0;
static uint32_t g_mapped_ibo_va = 0;
static uint32_t g_mapped_vbo_sz = 0;
static uint32_t g_mapped_ibo_sz = 0;

/* Cached GL strings in guest memory */
static uint32_t g_str_vendor = 0;
static uint32_t g_str_renderer = 0;
static uint32_t g_str_version = 0;
static uint32_t g_str_exts = 0;

/* EGL pointers */
static EGLDisplay (__stdcall *p_eglGetDisplay)(void *);
static EGLBoolean (__stdcall *p_eglInitialize)(EGLDisplay, EGLint *, EGLint *);
static EGLBoolean (__stdcall *p_eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
static EGLSurface (__stdcall *p_eglCreateWindowSurface)(EGLDisplay, EGLConfig, HWND, const EGLint *);
static EGLSurface (__stdcall *p_eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
static EGLBoolean (__stdcall *p_eglDestroySurface)(EGLDisplay, EGLSurface);
static EGLBoolean (__stdcall *p_eglQuerySurface)(EGLDisplay, EGLSurface, EGLint, EGLint *);
static EGLContext (__stdcall *p_eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
static EGLBoolean (__stdcall *p_eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
static EGLBoolean (__stdcall *p_eglSwapBuffers)(EGLDisplay, EGLSurface);
static EGLBoolean (__stdcall *p_eglSwapInterval)(EGLDisplay, EGLint);
static EGLBoolean (__stdcall *p_eglTerminate)(EGLDisplay);
static void *(__stdcall *p_eglGetProcAddress)(const char *);

/* GLES2 pointers */
static void (__stdcall *p_glActiveTexture)(uint32_t);
static void (__stdcall *p_glAttachShader)(uint32_t, uint32_t);
static void (__stdcall *p_glBindAttribLocation)(uint32_t, uint32_t, const char *);
static void (__stdcall *p_glBindBuffer)(uint32_t, uint32_t);
static void (__stdcall *p_glBindFramebuffer)(uint32_t, uint32_t);
static void (__stdcall *p_glBindRenderbuffer)(uint32_t, uint32_t);
static void (__stdcall *p_glBindTexture)(uint32_t, uint32_t);
static void (__stdcall *p_glBlendColor)(float, float, float, float);
static void (__stdcall *p_glBlendEquation)(uint32_t);
static void (__stdcall *p_glBlendFunc)(uint32_t, uint32_t);
static void (__stdcall *p_glBufferData)(uint32_t, intptr_t, const void *, uint32_t);
static void (__stdcall *p_glBufferSubData)(uint32_t, intptr_t, intptr_t, const void *);
static uint32_t (__stdcall *p_glCheckFramebufferStatus)(uint32_t);
static void (__stdcall *p_glClear)(uint32_t);
static void (__stdcall *p_glClearColor)(float, float, float, float);
static void (__stdcall *p_glClearDepthf)(float);
static void (__stdcall *p_glClearStencil)(int32_t);
static void (__stdcall *p_glColorMask)(uint8_t, uint8_t, uint8_t, uint8_t);
static void (__stdcall *p_glCompileShader)(uint32_t);
static void (__stdcall *p_glCompressedTexImage2D)(uint32_t, int32_t, uint32_t, int32_t, int32_t, int32_t, int32_t, const void *);
static void (__stdcall *p_glCompressedTexSubImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, int32_t, const void *);
static void (__stdcall *p_glCopyTexSubImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t);
static uint32_t (__stdcall *p_glCreateProgram)(void);
static uint32_t (__stdcall *p_glCreateShader)(uint32_t);
static void (__stdcall *p_glCullFace)(uint32_t);
static void (__stdcall *p_glDeleteBuffers)(int32_t, const uint32_t *);
static void (__stdcall *p_glDeleteFramebuffers)(int32_t, const uint32_t *);
static void (__stdcall *p_glDeleteProgram)(uint32_t);
static void (__stdcall *p_glDeleteRenderbuffers)(int32_t, const uint32_t *);
static void (__stdcall *p_glDeleteShader)(uint32_t);
static void (__stdcall *p_glDeleteTextures)(int32_t, const uint32_t *);
static void (__stdcall *p_glDepthFunc)(uint32_t);
static void (__stdcall *p_glDepthMask)(uint8_t);
static void (__stdcall *p_glDepthRangef)(float, float);
static void (__stdcall *p_glDisable)(uint32_t);
static void (__stdcall *p_glDisableVertexAttribArray)(uint32_t);
static void (__stdcall *p_glDrawArrays)(uint32_t, int32_t, int32_t);
static void (__stdcall *p_glDrawElements)(uint32_t, int32_t, uint32_t, const void *);
static void (__stdcall *p_glEnable)(uint32_t);
static void (__stdcall *p_glEnableVertexAttribArray)(uint32_t);
static void (__stdcall *p_glFlush)(void);
static void (__stdcall *p_glFramebufferRenderbuffer)(uint32_t, uint32_t, uint32_t, uint32_t);
static void (__stdcall *p_glFramebufferTexture2D)(uint32_t, uint32_t, uint32_t, uint32_t, int32_t);
static void (__stdcall *p_glFrontFace)(uint32_t);
static void (__stdcall *p_glGenBuffers)(int32_t, uint32_t *);
static void (__stdcall *p_glGenFramebuffers)(int32_t, uint32_t *);
static void (__stdcall *p_glGenRenderbuffers)(int32_t, uint32_t *);
static void (__stdcall *p_glGenTextures)(int32_t, uint32_t *);
static void (__stdcall *p_glGenerateMipmap)(uint32_t);
static void (__stdcall *p_glGetActiveAttrib)(uint32_t, uint32_t, int32_t, int32_t *, int32_t *, uint32_t *, char *);
static void (__stdcall *p_glGetActiveUniform)(uint32_t, uint32_t, int32_t, int32_t *, int32_t *, uint32_t *, char *);
static int32_t (__stdcall *p_glGetAttribLocation)(uint32_t, const char *);
static uint32_t (__stdcall *p_glGetError)(void);
static void (__stdcall *p_glGetFloatv)(uint32_t, float *);
static void (__stdcall *p_glGetIntegerv)(uint32_t, int32_t *);
static uint8_t (__stdcall *p_glIsEnabled)(uint32_t);
static void (__stdcall *p_glGetVertexAttribiv)(uint32_t, uint32_t, int32_t *);
static void (__stdcall *p_glGetVertexAttribPointerv)(uint32_t, uint32_t, void **);
static void (__stdcall *p_glGetProgramInfoLog)(uint32_t, int32_t, int32_t *, char *);
static void (__stdcall *p_glGetProgramiv)(uint32_t, uint32_t, int32_t *);
static void (__stdcall *p_glGetRenderbufferParameteriv)(uint32_t, uint32_t, int32_t *);
static void (__stdcall *p_glGetShaderInfoLog)(uint32_t, int32_t, int32_t *, char *);
static void (__stdcall *p_glGetShaderiv)(uint32_t, uint32_t, int32_t *);
static const uint8_t *(__stdcall *p_glGetString)(uint32_t);
static int32_t (__stdcall *p_glGetUniformLocation)(uint32_t, const char *);
static void (__stdcall *p_glLineWidth)(float);
static void (__stdcall *p_glLinkProgram)(uint32_t);
static void (__stdcall *p_glPixelStorei)(uint32_t, int32_t);
static void (__stdcall *p_glPolygonOffset)(float, float);
static void (__stdcall *p_glReadPixels)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void *);
static void (__stdcall *p_glRenderbufferStorage)(uint32_t, uint32_t, int32_t, int32_t);
static void (__stdcall *p_glRenderbufferStorageMultisample)(uint32_t, int32_t, uint32_t, int32_t, int32_t);
static void (__stdcall *p_glBlitFramebuffer)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t);
static void (__stdcall *p_glSampleCoverage)(float, uint8_t);
static void (__stdcall *p_glScissor)(int32_t, int32_t, int32_t, int32_t);
static void (__stdcall *p_glShaderSource)(uint32_t, int32_t, const char **, const int32_t *);
static void (__stdcall *p_glStencilFunc)(uint32_t, int32_t, uint32_t);
static void (__stdcall *p_glStencilMask)(uint32_t);
static void (__stdcall *p_glStencilOp)(uint32_t, uint32_t, uint32_t);
static void (__stdcall *p_glTexImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *);
static void (__stdcall *p_glTexParameterf)(uint32_t, uint32_t, float);
static void (__stdcall *p_glTexParameteri)(uint32_t, uint32_t, int32_t);
static void (__stdcall *p_glTexSubImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *);
static void (__stdcall *p_glUniform1f)(int32_t, float);
static void (__stdcall *p_glUniform1fv)(int32_t, int32_t, const float *);
static void (__stdcall *p_glUniform1i)(int32_t, int32_t);
static void (__stdcall *p_glUniform1iv)(int32_t, int32_t, const int32_t *);
static void (__stdcall *p_glUniform2fv)(int32_t, int32_t, const float *);
static void (__stdcall *p_glUniform2iv)(int32_t, int32_t, const int32_t *);
static void (__stdcall *p_glUniform3fv)(int32_t, int32_t, const float *);
static void (__stdcall *p_glUniform3iv)(int32_t, int32_t, const int32_t *);
static void (__stdcall *p_glUniform4fv)(int32_t, int32_t, const float *);
static void (__stdcall *p_glUniform4iv)(int32_t, int32_t, const int32_t *);
static void (__stdcall *p_glUniformMatrix4fv)(int32_t, int32_t, uint8_t, const float *);
static void (__stdcall *p_glUseProgram)(uint32_t);
static void (__stdcall *p_glVertexAttrib4f)(uint32_t, float, float, float, float);
static void (__stdcall *p_glVertexAttribPointer)(uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void *);
static void (__stdcall *p_glViewport)(int32_t, int32_t, int32_t, int32_t);

/* ---- Software PVRTC 2bpp/4bpp RGBA8888 Decoder ---- */
typedef struct { uint8_t r, g, b, a; } PxRGBA;

static inline uint32_t pvrtc_twiddle(uint32_t x, uint32_t y, uint32_t nbx, uint32_t nby) {
    uint32_t min_d = nbx < nby ? nbx : nby;
    uint32_t t = 0, bit = 1u, shift = 0;
    while (bit < min_d) {
        t |= (y & 1u) << shift;
        t |= (x & 1u) << (shift + 1u);
        x >>= 1;
        y >>= 1;
        shift += 2u;
        bit <<= 1;
    }
    if (nbx > nby) t |= (x << shift);
    else if (nby > nbx) t |= (y << shift);
    return t;
}

static inline PxRGBA pvrtc_color_a(uint32_t word, int has_alpha) {
    PxRGBA c;
    uint32_t col = (word >> 1) & 0x7FFFu;
    if (col & 0x4000u) {
        /* RGB 554: bits 13..9 = R(5), 8..4 = G(5), 3..0 = B(4) */
        uint32_t r = (col >> 9) & 0x1Fu;
        uint32_t g = (col >> 4) & 0x1Fu;
        uint32_t b = col & 0xFu;
        c.r = (uint8_t)((r << 3) | (r >> 2));
        c.g = (uint8_t)((g << 3) | (g >> 2));
        c.b = (uint8_t)((b << 4) | b);
        c.a = 255;
    } else {
        /* ARGB 3443: bits 13..11 = A(3), 10..7 = R(4), 6..3 = G(4), 2..0 = B(3) */
        uint32_t a = (col >> 11) & 0x7u;
        uint32_t r = (col >> 7) & 0xFu;
        uint32_t g = (col >> 3) & 0xFu;
        uint32_t b = col & 0x7u;
        c.a = has_alpha ? (uint8_t)((a << 5) | (a << 2) | (a >> 1)) : 255;
        c.r = (uint8_t)((r << 4) | r);
        c.g = (uint8_t)((g << 4) | g);
        c.b = (uint8_t)((b << 5) | (b << 2) | (b >> 1));
    }
    return c;
}

static inline PxRGBA pvrtc_color_b(uint32_t word, int has_alpha) {
    PxRGBA c;
    uint32_t col = (word >> 16) & 0xFFFFu;
    if (col & 0x8000u) {
        /* RGB 555: bits 14..10 = R(5), 9..5 = G(5), 4..0 = B(5) */
        uint32_t r = (col >> 10) & 0x1Fu;
        uint32_t g = (col >> 5) & 0x1Fu;
        uint32_t b = col & 0x1Fu;
        c.r = (uint8_t)((r << 3) | (r >> 2));
        c.g = (uint8_t)((g << 3) | (g >> 2));
        c.b = (uint8_t)((b << 3) | (b >> 2));
        c.a = 255;
    } else {
        /* ARGB 3444: bits 14..12 = A(3), 11..8 = R(4), 7..4 = G(4), 3..0 = B(4) */
        uint32_t a = (col >> 12) & 0x7u;
        uint32_t r = (col >> 8) & 0xFu;
        uint32_t g = (col >> 4) & 0xFu;
        uint32_t b = col & 0xFu;
        c.a = has_alpha ? (uint8_t)((a << 5) | (a << 2) | (a >> 1)) : 255;
        c.r = (uint8_t)((r << 4) | r);
        c.g = (uint8_t)((g << 4) | g);
        c.b = (uint8_t)((b << 4) | b);
    }
    return c;
}

static inline int pvrtc_2bpp_stored_weight(uint32_t mod_bits, int subx, int suby) {
    static const int w2[4] = {0, 3, 5, 8};
    int idx = suby * 4 + (subx >> 1);
    int m = (int)((mod_bits >> (idx * 2)) & 3u);
    if (idx == 0) m &= 2; /* bit 0 is submode flag; (0,0) LSB defaults to 0 */
    return w2[m];
}

static uint8_t *decode_pvrtc(const uint8_t *src, int w, int h, int is_2bpp, int has_alpha) {
    if (w <= 0 || h <= 0 || !src) return NULL;
    int bw = is_2bpp ? 8 : 4;
    int bh = 4;
    int min_w = is_2bpp ? 16 : 8;
    int min_h = 8;
    int tw = (w < min_w) ? min_w : w;
    int th = (h < min_h) ? min_h : h;
    int nbx = tw / bw;
    int nby = th / bh;
    uint8_t *out = (uint8_t *)calloc((size_t)w * (size_t)h * 4u, 1);
    if (!out) return NULL;

    for (int py = 0; py < h; py++) {
        int by0 = ((py - bh / 2) >= 0 ? (py - bh / 2) : (py - bh / 2 - (bh - 1))) / bh;
        int dy = (py - (by0 * bh + bh / 2));
        for (int px = 0; px < w; px++) {
            int bx0 = ((px - bw / 2) >= 0 ? (px - bw / 2) : (px - bw / 2 - (bw - 1))) / bw;
            int dx = (px - (bx0 * bw + bw / 2));

            PxRGBA ca[4], cb[4];
            for (int k = 0; k < 4; k++) {
                int bx = ((bx0 + (k & 1)) % nbx + nbx) % nbx;
                int by = ((by0 + (k >> 1)) % nby + nby) % nby;
                uint32_t tidx = pvrtc_twiddle((uint32_t)bx, (uint32_t)by, (uint32_t)nbx, (uint32_t)nby);
                uint32_t w1 = 0;
                memcpy(&w1, src + tidx * 8u + 4u, 4);
                ca[k] = pvrtc_color_a(w1, has_alpha);
                cb[k] = pvrtc_color_b(w1, has_alpha);
            }
            int wx0 = bw - dx, wx1 = dx;
            int wy0 = bh - dy, wy1 = dy;
            int w00 = wx0 * wy0, w10 = wx1 * wy0, w01 = wx0 * wy1, w11 = wx1 * wy1;
            int norm = bw * bh;
            int a_r = (ca[0].r * w00 + ca[1].r * w10 + ca[2].r * w01 + ca[3].r * w11) / norm;
            int a_g = (ca[0].g * w00 + ca[1].g * w10 + ca[2].g * w01 + ca[3].g * w11) / norm;
            int a_b = (ca[0].b * w00 + ca[1].b * w10 + ca[2].b * w01 + ca[3].b * w11) / norm;
            int a_a = (ca[0].a * w00 + ca[1].a * w10 + ca[2].a * w01 + ca[3].a * w11) / norm;
            int b_r = (cb[0].r * w00 + cb[1].r * w10 + cb[2].r * w01 + cb[3].r * w11) / norm;
            int b_g = (cb[0].g * w00 + cb[1].g * w10 + cb[2].g * w01 + cb[3].g * w11) / norm;
            int b_b = (cb[0].b * w00 + cb[1].b * w10 + cb[2].b * w01 + cb[3].b * w11) / norm;
            int b_a = (cb[0].a * w00 + cb[1].a * w10 + cb[2].a * w01 + cb[3].a * w11) / norm;

            int bx_self = (px / bw) % nbx;
            int by_self = (py / bh) % nby;
            uint32_t sidx = pvrtc_twiddle((uint32_t)bx_self, (uint32_t)by_self, (uint32_t)nbx, (uint32_t)nby);
            uint32_t mod_bits = 0, word1 = 0;
            memcpy(&mod_bits, src + sidx * 8u + 0u, 4);
            memcpy(&word1,    src + sidx * 8u + 4u, 4);
            int mode = (int)(word1 & 1u);
            int subx = px % bw;
            int suby = py % bh;
            int weight = 4; /* out of 8 */
            int punch = 0;

            if (!is_2bpp) {
                int m = (int)((mod_bits >> ((suby * 4 + subx) * 2)) & 3u);
                if (mode == 0) {
                    static const int w0[4] = {0, 3, 5, 8};
                    weight = w0[m];
                } else {
                    static const int w1[4] = {0, 4, 4, 8};
                    weight = w1[m];
                    if (m == 2 && has_alpha) punch = 1;
                }
            } else if (mode == 0) {
                int idx2 = suby * 8 + subx;
                int m = (int)((mod_bits >> idx2) & 1u);
                weight = m ? 8 : 0;
            } else {
                if (((subx ^ suby) & 1) == 0) {
                    weight = pvrtc_2bpp_stored_weight(mod_bits, subx, suby);
                } else {
                    /* Interpolate 4 orthogonal neighbors inside wrapped texel space */
                    const int dxn[4] = {-1, 1, 0, 0};
                    const int dyn[4] = {0, 0, -1, 1};
                    int sum = 0;
                    for (int ni = 0; ni < 4; ni++) {
                        int nx = (px + dxn[ni] + tw) % tw;
                        int ny = (py + dyn[ni] + th) % th;
                        int nbx_i = nx / bw, nby_i = ny / bh;
                        uint32_t nidx = pvrtc_twiddle((uint32_t)nbx_i, (uint32_t)nby_i, (uint32_t)nbx, (uint32_t)nby);
                        uint32_t nmod = 0, nw1 = 0;
                        memcpy(&nmod, src + nidx * 8u, 4);
                        memcpy(&nw1, src + nidx * 8u + 4u, 4);
                        if ((nw1 & 1u) == 0u) {
                            sum += ((nmod >> ((ny % bh) * 8 + (nx % bw))) & 1u) ? 8 : 0;
                        } else {
                            sum += pvrtc_2bpp_stored_weight(nmod, nx % bw, ny % bh);
                        }
                    }
                    weight = (sum + 2) / 4;
                }
            }

            size_t di = ((size_t)py * (size_t)w + (size_t)px) * 4u;
            out[di + 0] = (uint8_t)((a_r * (8 - weight) + b_r * weight) / 8);
            out[di + 1] = (uint8_t)((a_g * (8 - weight) + b_g * weight) / 8);
            out[di + 2] = (uint8_t)((a_b * (8 - weight) + b_b * weight) / 8);
            out[di + 3] = !has_alpha ? 255 : (punch ? 0 : (uint8_t)((a_a * (8 - weight) + b_a * weight) / 8));
        }
    }
    return out;
}

/* ---- Win32 DPI, Monitor, Display & Input ---- */
static TouchEventCb g_touch_cb = NULL;
static KeyEventCb g_key_cb = NULL;
static int g_has_packed_ds = 1;

static void ensure_virt_fbo_size(void);
static void blit_virtual_to_screen(void);
static void resolve_virt_msaa_if_needed(void);

typedef struct {
    uint32_t id;
    int32_t gw, gh;
    int32_t rw, rh;
} RttTrack;

#define MAX_RTT_TRACK 64
static RttTrack g_rtt_texs[MAX_RTT_TRACK];
static RttTrack g_rtt_rbos[MAX_RTT_TRACK];
static RttTrack g_rtt_fbos[MAX_RTT_TRACK];

/* Virtualization of the game's full-screen PostEffects RT.
 * On 4:3 the game creates a 1024x1024 RT that matches next_pow2(1024x768).
 * On 16:9 the logical screen is 1366x768 -> next_pow2 is 2048x1024, but the RT
 * is still created 1024x1024 and the viewport is clipped to 1024x768 while the
 * composite quad samples u=(x+0.5)/2048, v=(y+0.5)/1024 (so only 2/3 of the
 * rendered scene is displayed). We render into an internal pow2*k RT texture
 * at 1366x768 logical pixels so the composite UVs map exactly to the rendered
 * region. A second full-screen snapshot texture (reflection source) is updated
 * after each RT pass so the car body reflection shader can sample the previous
 * scene without a GL framebuffer feedback loop (and without the RT's pow2
 * padding mismatch). */
typedef struct {
    int32_t enabled, size, stride, type, norm, buf;
    void *ptr;
} SavedAttrib;

static void pe_copy_init(void);

#define MAX_FBO_META 128
typedef struct {
    uint32_t id, tex, depth_rb, stencil_rb;
    int active;
    int32_t gw, gh, pw, ph, logicalW, logicalH, scale;
    uint32_t pe_tex, pe_fbo, pe_depth_rbo;
    uint32_t r_tex, r_fbo;
    int32_t rw, rh;
    uint32_t last_frame;
} FboMeta;
static FboMeta g_fbo_meta[MAX_FBO_META];
static int32_t g_tex_gw[MAX_TRACKED_BUFS], g_tex_gh[MAX_TRACKED_BUFS];
static int32_t g_tex_ifmt[MAX_TRACKED_BUFS], g_tex_fmt[MAX_TRACKED_BUFS], g_tex_type[MAX_TRACKED_BUFS];
static uint8_t g_tex_is_null_rt[MAX_TRACKED_BUFS];


static int32_t next_pow2_int(int32_t v) {
    int32_t p = 1;
    while (p < v && p < (1 << 30)) p <<= 1;
    return p;
}

static FboMeta *fbo_meta_find(uint32_t id, int create) {
    if (!id) return NULL;
    int free_i = -1;
    for (int i = 0; i < MAX_FBO_META; i++) {
        if (g_fbo_meta[i].id == id) return &g_fbo_meta[i];
        if (!g_fbo_meta[i].id && free_i < 0) free_i = i;
    }
    if (!create) return NULL;
    int slot = (free_i >= 0) ? free_i : 0;
    memset(&g_fbo_meta[slot], 0, sizeof(FboMeta));
    g_fbo_meta[slot].id = id;
    return &g_fbo_meta[slot];
}

/* Drop the hidden real GL resources of a virtualized PostEffects RT while keeping
 * the guest FBO/texture association so it can be re-activated if the race binds
 * the same RT again later. */
static void fbo_meta_deactivate(FboMeta *m) {
    if (!m || !m->active) return;
    if (g_bound_fbo == m->id) {
        g_bound_fbo = 0;
        if (p_glBindFramebuffer) p_glBindFramebuffer(GL_FRAMEBUFFER, virt_draw_fbo());
    }
    uint32_t fbs[2];
    int nf = 0;
    if (m->pe_fbo) fbs[nf++] = m->pe_fbo;
    if (m->r_fbo) fbs[nf++] = m->r_fbo;
    if (nf && p_glDeleteFramebuffers) p_glDeleteFramebuffers(nf, fbs);
    if (m->pe_depth_rbo && p_glDeleteRenderbuffers) {
        uint32_t rb = m->pe_depth_rbo;
        p_glDeleteRenderbuffers(1, &rb);
    }
    uint32_t texs[2];
    int nt = 0;
    if (m->pe_tex) texs[nt++] = m->pe_tex;
    if (m->r_tex) texs[nt++] = m->r_tex;
    if (nt && p_glDeleteTextures) p_glDeleteTextures(nt, texs);
    m->active = 0;
    m->pe_tex = 0; m->pe_fbo = 0; m->pe_depth_rbo = 0;
    m->r_tex = 0; m->r_fbo = 0;
    m->gw = m->gh = m->pw = m->ph = 0;
    m->logicalW = m->logicalH = m->scale = 0;
    m->rw = m->rh = 0;
    m->last_frame = 0;
}

/* Release hidden real GL objects owned by a virtualized PostEffects RT and forget
 * the guest FBO mapping. Must run when the guest deletes the FBO/texture so that
 * recycled GL ids in later menus (Options/Career after a race) are not redirected
 * to the stale race RT. */
static void fbo_meta_release(FboMeta *m) {
    if (!m) return;
    fbo_meta_deactivate(m);
    memset(m, 0, sizeof(*m));
}

static void special_fbo_transform(const FboMeta *m, int32_t gx, int32_t gy, int32_t gw, int32_t gh,
                                  int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    int32_t x = gx, y = gy, w = gw, h = gh;
    int32_t maxw = (m->logicalW < m->gw) ? m->logicalW : m->gw;
    int32_t maxh = (m->logicalH < m->gh) ? m->logicalH : m->gh;
    if (w == maxw && m->logicalW > m->gw) {
        int32_t nw = m->logicalW - (x > 0 ? x : 0);
        if (nw > w) w = nw;
    }
    if (h == maxh && m->logicalH > m->gh) {
        int32_t nh = m->logicalH - (y > 0 ? y : 0);
        if (nh > h) h = nh;
    }
    int32_t k = m->scale > 0 ? m->scale : 1;
    *ox = x * k; *oy = y * k; *ow = w * k; *oh = h * k;
}

static uint32_t g_bound_tex_units[16];
static uint32_t g_active_tex_unit = 0;
static int g_pe_frame_had_rt = 0;
static int g_pe_r_updated = 0;

static void pe_rebind_special_tex(FboMeta *m) {
    if (!m || !m->active) return;
    for (uint32_t u = 0; u < 16; u++) {
        if (g_bound_tex_units[u] == m->tex) {
            p_glActiveTexture(GL_TEXTURE0 + u);
            p_glBindTexture(GL_TEXTURE_2D, (u == 2u) ? m->r_tex : m->pe_tex);
        }
    }
    p_glActiveTexture(GL_TEXTURE0 + (g_active_tex_unit & 15u));
}

static void pe_commit_special_fbo(FboMeta *m) {
    if (!m || !m->active || !m->pe_fbo || !m->r_fbo) return;
    if (!g_pe_copy_prog) pe_copy_init();
    if (!g_pe_copy_prog || !g_pe_copy_vbo || !m->pe_tex || !p_glViewport) return;
    int32_t k = m->scale > 0 ? m->scale : 1;
    int32_t pw = m->logicalW * k, ph = m->logicalH * k;

    uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
    uint8_t en_dp = p_glIsEnabled ? p_glIsEnabled(GL_DEPTH_TEST) : 0;
    uint8_t en_st = p_glIsEnabled ? p_glIsEnabled(GL_STENCIL_TEST) : 0;
    uint8_t en_cu = p_glIsEnabled ? p_glIsEnabled(GL_CULL_FACE) : 0;
    uint8_t en_bl = p_glIsEnabled ? p_glIsEnabled(GL_BLEND) : 0;
    int32_t prev_prog = 0, prev_vbo = 0, prev_active = GL_TEXTURE0, prev_tex = 0;
    int32_t prev_vp[4] = {0,0,0,0}, prev_cm[4] = {1,1,1,1};
    SavedAttrib saved[2];
    memset(saved, 0, sizeof(saved));
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    p_glGetIntegerv(GL_VIEWPORT, prev_vp);
    p_glGetIntegerv(GL_COLOR_WRITEMASK, prev_cm);
    for (uint32_t i = 0; i < 2; i++) {
        if (p_glGetVertexAttribiv) {
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &saved[i].enabled);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &saved[i].size);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &saved[i].stride);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &saved[i].type);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &saved[i].norm);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &saved[i].buf);
            if (p_glGetVertexAttribPointerv) p_glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &saved[i].ptr);
        }
        p_glDisableVertexAttribArray(i);
    }

    p_glBindFramebuffer(GL_FRAMEBUFFER, m->r_fbo);
    p_glDisable(GL_SCISSOR_TEST);
    p_glDisable(GL_DEPTH_TEST);
    p_glDisable(GL_STENCIL_TEST);
    p_glDisable(GL_CULL_FACE);
    p_glDisable(GL_BLEND);
    p_glColorMask(1, 1, 1, 1);
    p_glViewport(0, 0, m->rw, m->rh);
    p_glUseProgram(g_pe_copy_prog);
    p_glActiveTexture(GL_TEXTURE0);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    p_glBindTexture(GL_TEXTURE_2D, m->pe_tex);
    if (g_pe_copy_tex_loc >= 0) p_glUniform1i(g_pe_copy_tex_loc, 0);
    if (g_pe_copy_rect_loc >= 0 && p_glUniform4fv) {
        float rect[4] = { 0.0f, 0.0f, (float)pw / (float)m->pw, (float)ph / (float)m->ph };
        p_glUniform4fv(g_pe_copy_rect_loc, 1, rect);
    }
    if (g_pe_copy_texel_loc >= 0 && p_glUniform2fv) {
        float tx[2] = { 1.0f / (float)m->pw, 1.0f / (float)m->ph };
        p_glUniform2fv(g_pe_copy_texel_loc, 1, tx);
    }
    if (g_pe_copy_foot_loc >= 0 && p_glUniform2fv) {
        float ft[2] = { (k > 1) ? ((float)k * 0.35f) : 0.0f, (k > 1) ? ((float)k * 0.35f) : 0.0f };
        p_glUniform2fv(g_pe_copy_foot_loc, 1, ft);
    }
    p_glBindBuffer(GL_ARRAY_BUFFER, g_pe_copy_vbo);
    p_glEnableVertexAttribArray(0);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, (const void *)0);
    p_glEnableVertexAttribArray(1);
    p_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, (const void *)(uintptr_t)8);
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    p_glBindTexture(GL_TEXTURE_2D, (uint32_t)prev_tex);
    p_glActiveTexture((uint32_t)prev_active);
    for (uint32_t i = 0; i < 2; i++) {
        if (saved[i].size >= 1 && saved[i].size <= 4 && saved[i].type) {
            p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)saved[i].buf);
            p_glVertexAttribPointer(i, saved[i].size, (uint32_t)saved[i].type, (uint8_t)saved[i].norm, saved[i].stride, saved[i].ptr);
        }
        if (saved[i].enabled) p_glEnableVertexAttribArray(i);
        else p_glDisableVertexAttribArray(i);
    }
    p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)prev_vbo);
    p_glUseProgram((uint32_t)prev_prog);
    p_glColorMask((uint8_t)prev_cm[0], (uint8_t)prev_cm[1], (uint8_t)prev_cm[2], (uint8_t)prev_cm[3]);
    if (en_sc) p_glEnable(GL_SCISSOR_TEST); else p_glDisable(GL_SCISSOR_TEST);
    if (en_dp) p_glEnable(GL_DEPTH_TEST); else p_glDisable(GL_DEPTH_TEST);
    if (en_st) p_glEnable(GL_STENCIL_TEST); else p_glDisable(GL_STENCIL_TEST);
    if (en_cu) p_glEnable(GL_CULL_FACE); else p_glDisable(GL_CULL_FACE);
    if (en_bl) p_glEnable(GL_BLEND); else p_glDisable(GL_BLEND);
    p_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
}

static void pe_snapshot_screen_to_r(FboMeta *m) {
    if (!m || !m->active || !m->r_fbo || !g_blit_prog || !g_blit_vbo || !g_virt_tex) return;
    uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
    uint8_t en_dp = p_glIsEnabled ? p_glIsEnabled(GL_DEPTH_TEST) : 0;
    uint8_t en_st = p_glIsEnabled ? p_glIsEnabled(GL_STENCIL_TEST) : 0;
    uint8_t en_cu = p_glIsEnabled ? p_glIsEnabled(GL_CULL_FACE) : 0;
    uint8_t en_bl = p_glIsEnabled ? p_glIsEnabled(GL_BLEND) : 0;
    int32_t prev_fb = 0, prev_prog = 0, prev_vbo = 0, prev_active = GL_TEXTURE0, prev_tex = 0;
    int32_t prev_vp[4] = {0,0,0,0}, prev_cm[4] = {1,1,1,1};
    SavedAttrib saved[2];
    memset(saved, 0, sizeof(saved));
    p_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    p_glGetIntegerv(GL_VIEWPORT, prev_vp);
    p_glGetIntegerv(GL_COLOR_WRITEMASK, prev_cm);
    for (uint32_t i = 0; i < 2; i++) {
        if (p_glGetVertexAttribiv) {
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &saved[i].enabled);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &saved[i].size);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &saved[i].stride);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &saved[i].type);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &saved[i].norm);
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &saved[i].buf);
            if (p_glGetVertexAttribPointerv) p_glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &saved[i].ptr);
        }
        p_glDisableVertexAttribArray(i);
    }
    resolve_virt_msaa_if_needed();
    p_glBindFramebuffer(GL_FRAMEBUFFER, m->r_fbo);
    p_glDisable(GL_SCISSOR_TEST);
    p_glDisable(GL_DEPTH_TEST);
    p_glDisable(GL_STENCIL_TEST);
    p_glDisable(GL_CULL_FACE);
    p_glDisable(GL_BLEND);
    p_glColorMask(1, 1, 1, 1);
    p_glViewport(0, 0, m->rw, m->rh);
    p_glUseProgram(g_blit_prog);
    p_glActiveTexture(GL_TEXTURE0);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    p_glBindTexture(GL_TEXTURE_2D, g_virt_tex);
    if (g_blit_tex_loc >= 0) p_glUniform1i(g_blit_tex_loc, 0);
    if (g_blit_texel_loc >= 0 && p_glUniform2fv) {
        float tx[2] = { 1.0f / (float)g_cur_rb_w, 1.0f / (float)g_cur_rb_h };
        p_glUniform2fv(g_blit_texel_loc, 1, tx);
    }
    if (g_blit_sstap_loc >= 0 && p_glUniform1f) p_glUniform1f(g_blit_sstap_loc, 0.0f);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_pe_snap_vbo ? g_pe_snap_vbo : g_blit_vbo);
    p_glEnableVertexAttribArray(0);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, (const void *)0);
    p_glEnableVertexAttribArray(1);
    p_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, (const void *)(uintptr_t)8);
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    p_glBindTexture(GL_TEXTURE_2D, (uint32_t)prev_tex);
    p_glActiveTexture((uint32_t)prev_active);
    for (uint32_t i = 0; i < 2; i++) {
        if (saved[i].size >= 1 && saved[i].size <= 4 && saved[i].type) {
            p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)saved[i].buf);
            p_glVertexAttribPointer(i, saved[i].size, (uint32_t)saved[i].type, (uint8_t)saved[i].norm, saved[i].stride, saved[i].ptr);
        }
        if (saved[i].enabled) p_glEnableVertexAttribArray(i);
        else p_glDisableVertexAttribArray(i);
    }
    p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)prev_vbo);
    p_glUseProgram((uint32_t)prev_prog);
    p_glColorMask((uint8_t)prev_cm[0], (uint8_t)prev_cm[1], (uint8_t)prev_cm[2], (uint8_t)prev_cm[3]);
    if (en_sc) p_glEnable(GL_SCISSOR_TEST); else p_glDisable(GL_SCISSOR_TEST);
    if (en_dp) p_glEnable(GL_DEPTH_TEST); else p_glDisable(GL_DEPTH_TEST);
    if (en_st) p_glEnable(GL_STENCIL_TEST); else p_glDisable(GL_STENCIL_TEST);
    if (en_cu) p_glEnable(GL_CULL_FACE); else p_glDisable(GL_CULL_FACE);
    if (en_bl) p_glEnable(GL_BLEND); else p_glDisable(GL_BLEND);
    p_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    p_glBindFramebuffer(GL_FRAMEBUFFER, (uint32_t)prev_fb);
}

/* Before a car-body/reflection program draws, snapshot the scene rendered so far
 * (the city/track background, before the player car itself is drawn) into the
 * reflection texture R. This gives the car paint shader an environment-only
 * reflection instead of a stale/full frame containing the car itself. */
static void pe_maybe_reflection_snapshot(uint32_t prog, uint32_t fbo) {
    if (g_pe_r_updated) return;
    if (prog >= 4096u || !g_prog_ref[prog]) return;
    FboMeta *m = NULL;
    for (int i = 0; i < MAX_FBO_META; i++) {
        if (g_fbo_meta[i].active) { m = &g_fbo_meta[i]; break; }
    }
    if (!m) return;
    if (fbo == m->id) {
        pe_commit_special_fbo(m);
        p_glBindFramebuffer(GL_FRAMEBUFFER, m->pe_fbo);
        g_pe_r_updated = 1;
    } else if (fbo == 0 || fbo == g_screen_fbo) {
        pe_snapshot_screen_to_r(m);
        g_pe_r_updated = 1;
    }
}

static int try_activate_special_fbo(uint32_t fb) {
    if (!fb || fb == g_screen_fbo) return 0;
    FboMeta *m = fbo_meta_find(fb, 0);
    if (!m || m->active) return 0;
    if (!m->tex || m->tex >= MAX_TRACKED_BUFS || !g_tex_is_null_rt[m->tex]) return 0;
    int32_t gw = g_tex_gw[m->tex], gh = g_tex_gh[m->tex];
    if (gw != 1024 || gh != 1024) return 0;
    update_guest_logical_size();
    int32_t logicalW = g_guest_h, logicalH = g_guest_w;
    if (logicalW <= 0 || logicalH <= 0) return 0;
    int32_t base_w = next_pow2_int(logicalW), base_h = next_pow2_int(logicalH);
    int32_t expw = (logicalW < gw) ? logicalW : gw;
    int32_t exph = (logicalH < gh) ? logicalH : gh;
    if (!(g_guest_vp[0] == 0 && g_guest_vp[1] == 0 && g_guest_vp[2] == expw && g_guest_vp[3] == exph))
        return 0;
    /* Match native internal render resolution (or supersample it) on the RT pass
     * so alternating RT/direct frames do not pulse in sharpness. */
    int32_t targetW = res_render_height(); /* portrait height -> landscape width */
    int32_t targetH = res_render_width();  /* portrait width  -> landscape height */
    int32_t k = 1;
    if (targetW > 0 && logicalW > 0) {
        int32_t kw = (targetW + logicalW - 1) / logicalW;
        if (kw > k) k = kw;
    }
    if (targetH > 0 && logicalH > 0) {
        int32_t kh = (targetH + logicalH - 1) / logicalH;
        if (kh > k) k = kh;
    }
    if (k < 1) k = 1;
    int32_t max_tex = 8192;
    p_glGetIntegerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &max_tex);
    if (max_tex <= 0) max_tex = 8192;
    while (k > 1 && (base_w * k > max_tex || base_h * k > max_tex)) k--;
    int32_t pw = base_w * k, ph = base_h * k;
    int32_t prev_tex = 0, prev_rbo = 0, prev_fbo = 0;
    int32_t prev_active = GL_TEXTURE0, prev_cm[4] = {1,1,1,1};
    float prev_clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    p_glGetIntegerv(GL_RENDERBUFFER_BINDING, &prev_rbo);
    p_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    p_glGetIntegerv(GL_COLOR_WRITEMASK, prev_cm);
    if (p_glGetFloatv) p_glGetFloatv(GL_COLOR_CLEAR_VALUE, prev_clear);

    p_glGenTextures(1, &m->pe_tex);
    p_glBindTexture(GL_TEXTURE_2D, m->pe_tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glTexImage2D(GL_TEXTURE_2D, 0, g_tex_ifmt[m->tex], pw, ph, 0,
                   (uint32_t)g_tex_fmt[m->tex], (uint32_t)g_tex_type[m->tex], NULL);

    m->rw = logicalW; m->rh = logicalH;
    p_glGenTextures(1, &m->r_tex);
    p_glBindTexture(GL_TEXTURE_2D, m->r_tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glTexImage2D(GL_TEXTURE_2D, 0, g_tex_ifmt[m->tex], m->rw, m->rh, 0,
                   (uint32_t)g_tex_fmt[m->tex], (uint32_t)g_tex_type[m->tex], NULL);

    p_glGenRenderbuffers(1, &m->pe_depth_rbo);
    p_glBindRenderbuffer(GL_RENDERBUFFER, m->pe_depth_rbo);
    p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, pw, ph);

    p_glGenFramebuffers(1, &m->pe_fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, m->pe_fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m->pe_tex, 0);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m->pe_depth_rbo);
    uint32_t fbst = p_glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fbst != GL_FRAMEBUFFER_COMPLETE) {
        p_glBindRenderbuffer(GL_RENDERBUFFER, m->pe_depth_rbo);
        p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, pw, ph);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m->pe_depth_rbo);
    }

    p_glGenFramebuffers(1, &m->r_fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, m->r_fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m->r_tex, 0);
    p_glDisable(GL_SCISSOR_TEST);
    p_glColorMask(1, 1, 1, 1);
    p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    p_glClear(GL_COLOR_BUFFER_BIT);
    /* Never leak our internal clear color into guest GL state: the menu's car
     * reflection RT relies on the guest's glClearColor alpha (transparent vs
     * opaque) when it is cleared on subsequent frames. */
    p_glClearColor(prev_clear[0], prev_clear[1], prev_clear[2], prev_clear[3]);

    p_glColorMask((uint8_t)prev_cm[0], (uint8_t)prev_cm[1], (uint8_t)prev_cm[2], (uint8_t)prev_cm[3]);
    if (en_sc) p_glEnable(GL_SCISSOR_TEST);
    p_glBindRenderbuffer(GL_RENDERBUFFER, (uint32_t)prev_rbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, (uint32_t)prev_fbo);
    p_glBindTexture(GL_TEXTURE_2D, (uint32_t)prev_tex);
    p_glActiveTexture((uint32_t)prev_active);

    m->active = 1;
    m->gw = gw; m->gh = gh; m->pw = pw; m->ph = ph;
    m->logicalW = logicalW; m->logicalH = logicalH; m->scale = k;
    m->last_frame = g_frame_count;
    pe_rebind_special_tex(m);
    return 1;
}

static void rtt_track_remove(RttTrack *arr, uint32_t id) {
    if (!id) return;
    for (int i = 0; i < MAX_RTT_TRACK; i++) {
        if (arr[i].id == id) {
            arr[i].id = 0; arr[i].gw = arr[i].gh = arr[i].rw = arr[i].rh = 0;
        }
    }
}

static void rtt_track_set(RttTrack *arr, uint32_t id, int32_t gw, int32_t gh, int32_t rw, int32_t rh) {
    if (!id) return;
    int free_i = -1;
    for (int i = 0; i < MAX_RTT_TRACK; i++) {
        if (arr[i].id == id) {
            arr[i].gw = gw; arr[i].gh = gh; arr[i].rw = rw; arr[i].rh = rh;
            return;
        }
        if (arr[i].id == 0 && free_i < 0) free_i = i;
    }
    int slot = (free_i >= 0) ? free_i : 0;
    arr[slot].id = id;
    arr[slot].gw = gw; arr[slot].gh = gh; arr[slot].rw = rw; arr[slot].rh = rh;
}

static const RttTrack *rtt_track_find(const RttTrack *arr, uint32_t id) {
    if (!id) return NULL;
    for (int i = 0; i < MAX_RTT_TRACK; i++) {
        if (arr[i].id == id && arr[i].rw > 0 && arr[i].rh > 0) return &arr[i];
    }
    return NULL;
}

static int rtt_scaled_size(int32_t gw, int32_t gh, int32_t *rw_out, int32_t *rh_out) {
    if (g_cur_rb_w <= g_guest_w || g_guest_w <= 0 || gw < 512 || gh < 480) return 0;
    static int32_t s_max_dim = 0;
    if (s_max_dim == 0 && p_glGetIntegerv) {
        int32_t mr = 8192, mt = 8192;
        p_glGetIntegerv(0x84E8 /* GL_MAX_RENDERBUFFER_SIZE */, &mr);
        p_glGetIntegerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &mt);
        s_max_dim = (mr < mt) ? mr : mt;
        if (s_max_dim < 2048) s_max_dim = 2048;
    }
    int32_t max_dim = s_max_dim ? s_max_dim : 8192;
    int32_t long_s = (g_cur_rb_h > g_cur_rb_w) ? g_cur_rb_h : g_cur_rb_w;
    int32_t short_s = (g_cur_rb_h > g_cur_rb_w) ? g_cur_rb_w : g_cur_rb_h;
    int32_t rw = gw, rh = gh;
    if ((gw == 1228 && gh == 921) || (gw == 1024 && gh == 768)) {
        rw = long_s; rh = short_s;
    } else if ((gw == 921 && gh == 1228) || (gw == 768 && gh == 1024)) {
        rw = short_s; rh = long_s;
    } else {
        int32_t scale = (g_cur_rb_w + g_guest_w / 2) / g_guest_w;
        if (scale < 2) scale = 2;
        if (scale > 4) scale = 4;
        rw = gw * scale;
        rh = gh * scale;
    }
    if (rw > max_dim) { rh = (int32_t)((int64_t)rh * max_dim / rw); rw = max_dim; }
    if (rh > max_dim) { rw = (int32_t)((int64_t)rw * max_dim / rh); rh = max_dim; }
    if (rw <= gw && rh <= gh) return 0;
    *rw_out = rw;
    *rh_out = rh;
    return 1;
}

static inline void scale_rtt_rect(const RttTrack *f, int32_t x, int32_t y, int32_t w, int32_t h,
                                  int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    double sx = (double)f->rw / (double)f->gw;
    double sy = (double)f->rh / (double)f->gh;
    int32_t x0 = (int32_t)llround((double)x * sx);
    int32_t y0 = (int32_t)llround((double)y * sy);
    int32_t x1 = (int32_t)llround((double)(x + w) * sx);
    int32_t y1 = (int32_t)llround((double)(y + h) * sy);
    *ox = x0; *oy = y0;
    *ow = (x1 > x0) ? (x1 - x0) : 0;
    *oh = (y1 > y0) ? (y1 - y0) : 0;
}

static inline void scale_guest_to_rb(int32_t x, int32_t y, int32_t w, int32_t h,
                                       int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    if (g_cur_rb_w == g_guest_w && g_cur_rb_h == g_guest_h) {
        *ox = x; *oy = y; *ow = w; *oh = h;
        return;
    }
    double sx = (double)g_cur_rb_w / (double)g_guest_w;
    double sy = (double)g_cur_rb_h / (double)g_guest_h;
    int32_t x0 = (int32_t)llround((double)x * sx);
    int32_t y0 = (int32_t)llround((double)y * sy);
    int32_t x1 = (int32_t)llround((double)(x + w) * sx);
    int32_t y1 = (int32_t)llround((double)(y + h) * sy);
    *ox = x0;
    *oy = y0;
    *ow = (x1 > x0) ? (x1 - x0) : 0;
    *oh = (y1 > y0) ? (y1 - y0) : 0;
}

static void apply_active_viewport_scissor(void) {
    int on_screen = (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo);
    const RttTrack *rt = on_screen ? NULL : rtt_track_find(g_rtt_fbos, g_bound_fbo);
    FboMeta *sf = on_screen ? NULL : fbo_meta_find(g_bound_fbo, 0);
    if (!sf || !sf->active) sf = NULL;
    if (on_screen && g_fbo_dirty) ensure_virt_fbo_size();
    if (p_glViewport) {
        if (on_screen) {
            int32_t sx, sy, sw, sh;
            scale_guest_to_rb(g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3], &sx, &sy, &sw, &sh);
            p_glViewport(sx, sy, sw, sh);
        } else if (sf) {
            int32_t sx, sy, sw, sh;
            special_fbo_transform(sf, g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3], &sx, &sy, &sw, &sh);
            p_glViewport(sx, sy, sw, sh);
        } else if (rt) {
            int32_t sx, sy, sw, sh;
            scale_rtt_rect(rt, g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3], &sx, &sy, &sw, &sh);
            p_glViewport(sx, sy, sw, sh);
        } else {
            p_glViewport(g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3]);
        }
    }
    if (g_guest_sc_set && p_glScissor) {
        if (on_screen) {
            int32_t sx, sy, sw, sh;
            scale_guest_to_rb(g_guest_sc[0], g_guest_sc[1], g_guest_sc[2], g_guest_sc[3], &sx, &sy, &sw, &sh);
            p_glScissor(sx, sy, sw, sh);
        } else if (sf) {
            int32_t sx, sy, sw, sh;
            special_fbo_transform(sf, g_guest_sc[0], g_guest_sc[1], g_guest_sc[2], g_guest_sc[3], &sx, &sy, &sw, &sh);
            p_glScissor(sx, sy, sw, sh);
        } else if (rt) {
            int32_t sx, sy, sw, sh;
            scale_rtt_rect(rt, g_guest_sc[0], g_guest_sc[1], g_guest_sc[2], g_guest_sc[3], &sx, &sy, &sw, &sh);
            p_glScissor(sx, sy, sw, sh);
        } else {
            p_glScissor(g_guest_sc[0], g_guest_sc[1], g_guest_sc[2], g_guest_sc[3]);
        }
    }
}

static uint8_t g_tex_mip_filter[MAX_TRACKED_BUFS];
static uint8_t g_tex_aniso_val[MAX_TRACKED_BUFS];
static uint8_t g_prog_seen_mask[1024], g_prog_seen_dif[1024], g_prog_mask2d[1024];

int gl_win32_msaa_samples(void) {
    return g_msaa_samples;
}

static inline void maybe_apply_anisotropy(uint32_t tgt, uint32_t pname, int32_t param) {
    if (tgt != GL_TEXTURE_2D || pname != GL_TEXTURE_MIN_FILTER || g_max_aniso < 1.5f || !p_glTexParameterf) return;
    if (param == 0x2601 || (param >= 0x2700 && param <= 0x2703)) {
        uint32_t tid = g_bound_tex_units[g_active_tex_unit & 15u];
        if (tid > 0 && tid < MAX_TRACKED_BUFS) g_tex_mip_filter[tid] = 1u;
        float want = video_get_anisotropy_float();
        if (want > g_max_aniso) want = g_max_aniso;
        if (want < 1.0f) want = 1.0f;
        p_glTexParameterf(tgt, GL_TEXTURE_MAX_ANISOTROPY_EXT, want);
        if (tid > 0 && tid < MAX_TRACKED_BUFS) g_tex_aniso_val[tid] = (uint8_t)video_get_anisotropy();
    }
}

void gl_win32_enable_dpi_awareness(void) {
    HMODULE u32 = GetModuleHandleA("user32.dll");
    if (!u32) u32 = LoadLibraryA("user32.dll");
    if (u32) {
        typedef BOOL (WINAPI *PFN_SetCtx)(HANDLE);
        PFN_SetCtx p_set_ctx = (PFN_SetCtx)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (p_set_ctx && p_set_ctx((HANDLE)(intptr_t)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */)) {
            return;
        }
        typedef BOOL (WINAPI *PFN_SetLegacy)(void);
        PFN_SetLegacy p_legacy = (PFN_SetLegacy)(void *)GetProcAddress(u32, "SetProcessDPIAware");
        if (p_legacy) p_legacy();
    }
}

static HMONITOR select_target_monitor(HWND hwnd) {
    if (hwnd) return MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    POINT pt;
    if (GetCursorPos(&pt)) return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    return MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void gl_win32_query_monitor_size(int *w_out, int *h_out) {
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoA(select_target_monitor(g_hwnd), &mi)) {
        if (w_out) *w_out = (int)(mi.rcMonitor.right - mi.rcMonitor.left);
        if (h_out) *h_out = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
    } else {
        if (w_out) *w_out = GetSystemMetrics(SM_CXSCREEN);
        if (h_out) *h_out = GetSystemMetrics(SM_CYSCREEN);
    }
}

static void compute_toggle_windowed_size(const MONITORINFO *mi, int *w_io, int *h_io) {
    int work_w = (int)(mi->rcWork.right - mi->rcWork.left);
    int work_h = (int)(mi->rcWork.bottom - mi->rcWork.top);
    int w = *w_io, h = *h_io;
    if (w >= work_w || h >= work_h) {
        /* Fit inside 4/5 of the monitor work area while preserving 16:9 widescreen aspect. */
        w = (work_w * 4) / 5;
        h = (w * 9) / 16;
        if (h > (work_h * 4) / 5) {
            h = (work_h * 4) / 5;
            w = (h * 16) / 9;
        }
        if (w < 640) w = 640;
        if (h < 360) h = 360;
    }
    *w_io = w;
    *h_io = h;
}

static void compute_centered_window_rect(const MONITORINFO *mi, int cw, int ch, RECT *out) {
    RECT rc = { 0, 0, cw, ch };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    int ww = (int)(rc.right - rc.left);
    int wh = (int)(rc.bottom - rc.top);
    int avail_w = (int)(mi->rcWork.right - mi->rcWork.left);
    int avail_h = (int)(mi->rcWork.bottom - mi->rcWork.top);
    int x = (int)mi->rcWork.left + (avail_w > ww ? (avail_w - ww) / 2 : 0);
    int y = (int)mi->rcWork.top  + (avail_h > wh ? (avail_h - wh) / 2 : 0);
    out->left = x; out->top = y; out->right = x + ww; out->bottom = y + wh;
}

void gl_win32_set_fullscreen(int fullscreen) {
    g_start_fullscreen = fullscreen ? 1 : 0;
}

void gl_win32_on_resolution_changed(void) {
    update_guest_logical_size();
    g_fbo_dirty = 1;
}

void gl_win32_set_vsync(int interval) {
    if (g_egl_dpy && p_eglSwapInterval) {
        p_eglSwapInterval(g_egl_dpy, interval ? 1 : 0);
    }
}

void gl_win32_apply_display_mode(int fullscreen, int w, int h) {
    if (w < 320) w = ASPHALT6_DEFAULT_W;
    if (h < 240) h = ASPHALT6_DEFAULT_H;
    update_guest_logical_size();

    if (g_headless) {
        res_set_window_size(w, h);
        g_fbo_dirty = 1;
        if (g_egl_dpy && g_egl_cfg && p_eglCreatePbufferSurface && p_eglMakeCurrent) {
            EGLint pb_attrs[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE };
            EGLSurface ns = p_eglCreatePbufferSurface(g_egl_dpy, g_egl_cfg, pb_attrs);
            if (ns) {
                p_eglMakeCurrent(g_egl_dpy, ns, ns, g_egl_ctx);
                if (g_egl_surf && p_eglDestroySurface) p_eglDestroySurface(g_egl_dpy, g_egl_surf);
                g_egl_surf = ns;
            }
        }
        return;
    }

    if (!g_hwnd) return;
    DWORD style = (DWORD)GetWindowLongPtrA(g_hwnd, GWL_STYLE);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    int has_mi = GetMonitorInfoA(select_target_monitor(g_hwnd), &mi) != 0;

    if (fullscreen) {
        if (!g_fullscreen) {
            memset(&g_prev_wp, 0, sizeof(g_prev_wp));
            g_prev_wp.length = sizeof(g_prev_wp);
            GetWindowPlacement(g_hwnd, &g_prev_wp);
        }
        /* Update g_fullscreen before SetWindowPos so synchronous WM_SIZE sees the new state */
        g_fullscreen = 1;
        DWORD fs_style = (style & ~(DWORD)WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        SetWindowLongPtrA(g_hwnd, GWL_STYLE, (LONG_PTR)fs_style);
        if (has_mi) {
            int mw = (int)(mi.rcMonitor.right - mi.rcMonitor.left);
            int mh = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
            SetWindowPos(g_hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top, mw, mh,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        g_fullscreen = 0;
        DWORD win_style = (style & ~(DWORD)WS_POPUP) | WS_OVERLAPPEDWINDOW;
        SetWindowLongPtrA(g_hwnd, GWL_STYLE, (LONG_PTR)win_style);
        RECT wrc = { 0, 0, w, h };
        if (has_mi) compute_centered_window_rect(&mi, w, h, &wrc);
        else AdjustWindowRect(&wrc, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST,
                     wrc.left, wrc.top, wrc.right - wrc.left, wrc.bottom - wrc.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }

    RECT crect;
    if (GetClientRect(g_hwnd, &crect)) {
        int cw = (int)(crect.right - crect.left);
        int ch = (int)(crect.bottom - crect.top);
        if (cw >= 64 && ch >= 64) {
            res_set_window_size(cw, ch);
            g_fbo_dirty = 1;
        }
    }
}

void gl_win32_toggle_fullscreen(void) {
    if (!g_hwnd || g_headless) return;
    DWORD style = (DWORD)GetWindowLongPtrA(g_hwnd, GWL_STYLE);
    if (!g_fullscreen) {
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        memset(&g_prev_wp, 0, sizeof(g_prev_wp));
        g_prev_wp.length = sizeof(g_prev_wp);
        if (GetWindowPlacement(g_hwnd, &g_prev_wp) &&
            GetMonitorInfoA(select_target_monitor(g_hwnd), &mi)) {
            g_fullscreen = 1;
            DWORD fs_style = (style & ~(DWORD)WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
            SetWindowLongPtrA(g_hwnd, GWL_STYLE, (LONG_PTR)fs_style);
            SetWindowPos(g_hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        g_fullscreen = 0;
        DWORD win_style = (style & ~(DWORD)WS_POPUP) | WS_OVERLAPPEDWINDOW;
        SetWindowLongPtrA(g_hwnd, GWL_STYLE, (LONG_PTR)win_style);
        if (g_prev_wp.length == sizeof(g_prev_wp) &&
            g_prev_wp.rcNormalPosition.right > g_prev_wp.rcNormalPosition.left) {
            SetWindowPlacement(g_hwnd, &g_prev_wp);
            SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            MONITORINFO mi;
            memset(&mi, 0, sizeof(mi));
            mi.cbSize = sizeof(mi);
            RECT wrc = { 0, 0, ASPHALT6_DEFAULT_W, ASPHALT6_DEFAULT_H };
            if (GetMonitorInfoA(select_target_monitor(g_hwnd), &mi)) {
                int ww = ASPHALT6_DEFAULT_W, wh = ASPHALT6_DEFAULT_H;
                compute_toggle_windowed_size(&mi, &ww, &wh);
                compute_centered_window_rect(&mi, ww, wh, &wrc);
            } else {
                AdjustWindowRect(&wrc, WS_OVERLAPPEDWINDOW, FALSE);
            }
            SetWindowPos(g_hwnd, HWND_NOTOPMOST,
                         wrc.left, wrc.top, wrc.right - wrc.left, wrc.bottom - wrc.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    }
    RECT crect;
    if (GetClientRect(g_hwnd, &crect)) {
        int cw = (int)(crect.right - crect.left);
        int ch = (int)(crect.bottom - crect.top);
        if (cw >= 64 && ch >= 64) {
            res_set_window_size(cw, ch);
            g_fbo_dirty = 1;
        }
    }
    video_notify_fullscreen(g_fullscreen);
}

void *gl_win32_get_gles_proc(const char *name) {
    if (!g_gles_mod || !name) return NULL;
    return (void *)GetProcAddress(g_gles_mod, name);
}

uint32_t gl_win32_bound_fbo(void) {
    return g_bound_fbo;
}

/* Map desktop window client pixel (wx, wy) -> virtual iPad portrait UIKit (vx, vy) */
static inline void win_to_guest_touch(float wx, float wy, float *vx, float *vy) {
    asphalt6_win_to_guest_touch(wx, wy, vx, vy);
}

void gl_win32_win_to_guest(float wx, float wy, float *vx, float *vy) {
    asphalt6_win_to_guest_touch(wx, wy, vx, vy);
}

void gl_win32_design_to_guest(float dx, float dy, float *vx, float *vy) {
    asphalt6_design_to_guest_touch(dx, dy, vx, vy);
}

void gl_win32_set_capture_step(int step) {
    if (step > 0) g_capture_step = step;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            g_should_quit = 1;
            PostQuitMessage(0);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            if (mmi->ptMinTrackSize.x < 320) mmi->ptMinTrackSize.x = 320;
            if (mmi->ptMinTrackSize.y < 240) mmi->ptMinTrackSize.y = 240;
            if (mmi->ptMaxTrackSize.x < 16384) mmi->ptMaxTrackSize.x = 16384;
            if (mmi->ptMaxTrackSize.y < 16384) mmi->ptMaxTrackSize.y = 16384;
            return 0;
        }
        case WM_DISPLAYCHANGE:
            if (g_fullscreen && !IsIconic(hwnd)) {
                MONITORINFO mi;
                memset(&mi, 0, sizeof(mi));
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoA(select_target_monitor(hwnd), &mi)) {
                    SetWindowPos(hwnd, HWND_TOP,
                                 mi.rcMonitor.left, mi.rcMonitor.top,
                                 mi.rcMonitor.right - mi.rcMonitor.left,
                                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                                 SWP_NOOWNERZORDER | SWP_NOACTIVATE);
                }
            }
            return 0;
        case WM_DPICHANGED:
            if (!g_fullscreen) {
                const RECT *suggested = (const RECT *)lp;
                SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        case WM_SIZE: {
            int w = (int)LOWORD(lp);
            int h = (int)HIWORD(lp);
            if (wp != SIZE_MINIMIZED && w >= 64 && h >= 64) {
                res_set_window_size(w, h);
                update_guest_logical_size();
                if (!g_fullscreen) video_notify_custom_size(w, h);
                g_fbo_dirty = 1;
                if (g_virt_tex && g_egl_dpy && g_egl_surf && p_eglSwapBuffers) {
                    blit_virtual_to_screen();
                    pc_ui_render();
                    p_eglSwapBuffers(g_egl_dpy, g_egl_surf);
                }
            }
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wp) == WA_INACTIVE) {
                if (g_key_cb) g_key_cb(-1, 0);
                if (g_mouse_down) {
                    g_mouse_down = 0;
                    ReleaseCapture();
                    if (g_touch_cb) g_touch_cb(2, 1, 0.0f, 0.0f);
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (pc_ui_handle_mouse(0, 0, mx, my)) return 0;
            g_mouse_down = 1;
            SetCapture(hwnd);
            if (g_touch_cb) {
                float vx, vy;
                win_to_guest_touch((float)mx, (float)my, &vx, &vy);
                g_touch_cb(0, 1, vx, vy);
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (pc_ui_handle_mouse(0, 1, mx, my)) return 0;
            return 0;
        }
        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (pc_ui_handle_mouse(2, 0, mx, my)) return 0;
            if (g_mouse_down && g_touch_cb) {
                float vx, vy;
                win_to_guest_touch((float)mx, (float)my, &vx, &vy);
                g_touch_cb(1, 1, vx, vy);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (pc_ui_handle_mouse(1, 0, mx, my)) {
                if (g_mouse_down) { g_mouse_down = 0; ReleaseCapture(); }
                return 0;
            }
            if (g_mouse_down) {
                g_mouse_down = 0;
                ReleaseCapture();
                if (g_touch_cb) {
                    float vx, vy;
                    win_to_guest_touch((float)mx, (float)my, &vx, &vy);
                    g_touch_cb(2, 1, vx, vy);
                }
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (g_mouse_down) {
                g_mouse_down = 0;
                if (g_touch_cb) g_touch_cb(2, 1, 0.0f, 0.0f);
            }
            return 0;
        case WM_SYSKEYDOWN:
        case WM_KEYDOWN: {
            int first_press = !(lp & (1 << 30));
            if (((msg == WM_SYSKEYDOWN && wp == VK_RETURN) || wp == VK_F11) && first_press) {
                gl_win32_toggle_fullscreen();
                return 0;
            }
            if (wp == VK_F3 && first_press) {
                pc_ui_toggle();
                if (g_key_cb) g_key_cb(-1, 0);
                return 0;
            }
            if (pc_ui_is_open()) {
                if (first_press) pc_ui_handle_key((uint16_t)wp, 1);
                return 0;
            }
            if (msg == WM_SYSKEYDOWN) break;
            if (g_key_cb && first_press) g_key_cb((int)wp, 1);
            return 0;
        }
        case WM_SYSKEYUP:
        case WM_KEYUP:
            if (msg == WM_SYSKEYUP) break;
            if (g_key_cb) g_key_cb((int)wp, 0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void ensure_virt_fbo_size(void) {
    if (!g_virt_tex || !g_virt_ds_rbo || !g_virt_fbo || !g_fbo_dirty) return;
    g_fbo_dirty = 0;
    update_guest_logical_size();
    int rw = res_render_width();
    int rh = res_render_height();
    int exact_1to1 = (rw == g_resolution.vp_h && rh == g_resolution.vp_w);
    uint32_t blit_filt = exact_1to1 ? GL_NEAREST : GL_LINEAR;

    int32_t prev_tex = 0, prev_rbo = 0, prev_fbo = 0;
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    p_glGetIntegerv(GL_RENDERBUFFER_BINDING, &prev_rbo);
    p_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);

    p_glBindTexture(GL_TEXTURE_2D, g_virt_tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (int32_t)blit_filt);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (int32_t)blit_filt);
    if (rw != g_cur_rb_w || rh != g_cur_rb_h) {
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, rw, rh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

        p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_ds_rbo);
        p_glRenderbufferStorage(GL_RENDERBUFFER, g_has_packed_ds ? GL_DEPTH24_STENCIL8_OES : GL_DEPTH_COMPONENT16, rw, rh);

        if (g_virt_msaa_fbo && g_msaa_samples >= 2 && p_glRenderbufferStorageMultisample) {
            p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_msaa_color_rbo);
            p_glRenderbufferStorageMultisample(GL_RENDERBUFFER, g_msaa_samples, GL_RGBA8_OES, rw, rh);
            p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_msaa_ds_rbo);
            p_glRenderbufferStorageMultisample(GL_RENDERBUFFER, g_msaa_samples, GL_DEPTH24_STENCIL8_OES, rw, rh);
        }
        g_cur_rb_w = rw;
        g_cur_rb_h = rh;
    }
    p_glBindTexture(GL_TEXTURE_2D, (uint32_t)prev_tex);
    p_glBindRenderbuffer(GL_RENDERBUFFER, (uint32_t)prev_rbo);

    if (prev_fbo == (int32_t)g_virt_fbo || (g_virt_msaa_fbo && prev_fbo == (int32_t)g_virt_msaa_fbo)) {
        int32_t ox, oy, ow, oh;
        scale_guest_to_rb(g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3], &ox, &oy, &ow, &oh);
        p_glViewport(ox, oy, ow, oh);
        if (g_guest_sc_set) {
            scale_guest_to_rb(g_guest_sc[0], g_guest_sc[1], g_guest_sc[2], g_guest_sc[3], &ox, &oy, &ow, &oh);
            p_glScissor(ox, oy, ow, oh);
        }
    }
    p_glBindFramebuffer(GL_FRAMEBUFFER, (uint32_t)prev_fbo);
}

void gl_win32_set_config(int width, int height, int headless, int max_frames, const char *capture_dir) {
    if (width > 0) g_cfg_w = width;
    if (height > 0) g_cfg_h = height;
    res_set_window_size(g_cfg_w, g_cfg_h);
    update_guest_logical_size();
    g_headless = headless;
    g_max_frames = max_frames;
    if (capture_dir && *capture_dir) {
        snprintf(g_capture_dir, sizeof(g_capture_dir), "%s", capture_dir);
        CreateDirectoryA(g_capture_dir, NULL);
    }
}

static void pe_copy_init(void) {
    if (g_pe_copy_prog) return;
    static const char *vs_src =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n";
    static const char *fs_src =
        "precision highp float;\n"
        "varying vec2 v_uv;\n"
        "uniform sampler2D u_tex;\n"
        "uniform vec4 u_rect;\n"
        "uniform vec2 u_texel;\n"
        "uniform vec2 u_foot;\n"
        "void main() {\n"
        "    vec2 uv = mix(u_rect.xy, u_rect.zw, v_uv);\n"
        "    if (u_foot.x > 0.0) {\n"
        "        vec2 d = u_texel * u_foot;\n"
        "        vec4 c = texture2D(u_tex, uv) * 0.4;\n"
        "        c += texture2D(u_tex, uv + vec2(-d.x, -d.y)) * 0.15;\n"
        "        c += texture2D(u_tex, uv + vec2( d.x, -d.y)) * 0.15;\n"
        "        c += texture2D(u_tex, uv + vec2(-d.x,  d.y)) * 0.15;\n"
        "        c += texture2D(u_tex, uv + vec2( d.x,  d.y)) * 0.15;\n"
        "        gl_FragColor = c;\n"
        "    } else {\n"
        "        gl_FragColor = texture2D(u_tex, uv);\n"
        "    }\n"
        "}\n";
    uint32_t vs = p_glCreateShader(GL_VERTEX_SHADER);
    uint32_t fs = p_glCreateShader(GL_FRAGMENT_SHADER);
    p_glShaderSource(vs, 1, &vs_src, NULL);
    p_glShaderSource(fs, 1, &fs_src, NULL);
    p_glCompileShader(vs);
    p_glCompileShader(fs);
    g_pe_copy_prog = p_glCreateProgram();
    p_glAttachShader(g_pe_copy_prog, vs);
    p_glAttachShader(g_pe_copy_prog, fs);
    if (p_glBindAttribLocation) {
        p_glBindAttribLocation(g_pe_copy_prog, 0, "a_pos");
        p_glBindAttribLocation(g_pe_copy_prog, 1, "a_uv");
    }
    p_glLinkProgram(g_pe_copy_prog);
    g_pe_copy_tex_loc = p_glGetUniformLocation(g_pe_copy_prog, "u_tex");
    g_pe_copy_rect_loc = p_glGetUniformLocation(g_pe_copy_prog, "u_rect");
    g_pe_copy_texel_loc = p_glGetUniformLocation(g_pe_copy_prog, "u_texel");
    g_pe_copy_foot_loc = p_glGetUniformLocation(g_pe_copy_prog, "u_foot");
    p_glDeleteShader(vs);
    p_glDeleteShader(fs);
    static const float verts[16] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
         1.0f,  1.0f, 1.0f, 1.0f
    };
    p_glGenBuffers(1, &g_pe_copy_vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_pe_copy_vbo);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, 0x88E4 /* GL_STATIC_DRAW */);
    p_glBindBuffer(GL_ARRAY_BUFFER, 0);
    /* Vertically-flipped variant of the portrait->landscape blit quad: direct
     * frames snapshot the virtual screen into the reflection texture in the
     * same orientation as the PostEffects RT (which is vertically flipped
     * relative to the presented upright screen). */
    static const float snap_verts[16] = {
        -1.0f, -1.0f, 1.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
         1.0f,  1.0f, 0.0f, 0.0f
    };
    p_glGenBuffers(1, &g_pe_snap_vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_pe_snap_vbo);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(snap_verts), snap_verts, 0x88E4 /* GL_STATIC_DRAW */);
    p_glBindBuffer(GL_ARRAY_BUFFER, 0);
}

int gl_win32_init(const char *angle_dir, const char *title) {
    char buf[MAX_PATH];
    SetDllDirectoryA(angle_dir);
    snprintf(buf, sizeof(buf), "%s\\libEGL.dll", angle_dir);
    g_egl_mod = LoadLibraryA(buf);
    snprintf(buf, sizeof(buf), "%s\\libGLESv2.dll", angle_dir);
    g_gles_mod = LoadLibraryA(buf);
    if (!g_egl_mod || !g_gles_mod) {
        fprintf(stderr, "FATAL: failed to load ANGLE DLLs from %s (err=%lu)\n", angle_dir, GetLastError());
        return -1;
    }

#define LOAD_EGL(x) p_##x = (void *)GetProcAddress(g_egl_mod, #x); if (!p_##x) { fprintf(stderr, "Missing EGL: %s\n", #x); return -1; }
#define LOAD_EGL_OPT(x) p_##x = (void *)GetProcAddress(g_egl_mod, #x)
#define LOAD_GL(x)  p_##x = (void *)GetProcAddress(g_gles_mod, #x)
    LOAD_EGL(eglGetDisplay);
    LOAD_EGL(eglInitialize);
    LOAD_EGL(eglChooseConfig);
    LOAD_EGL(eglCreateWindowSurface);
    LOAD_EGL(eglCreatePbufferSurface);
    LOAD_EGL_OPT(eglDestroySurface);
    LOAD_EGL_OPT(eglQuerySurface);
    LOAD_EGL(eglCreateContext);
    LOAD_EGL(eglMakeCurrent);
    LOAD_EGL(eglSwapBuffers);
    LOAD_EGL(eglSwapInterval);
    LOAD_EGL(eglTerminate);
    LOAD_EGL_OPT(eglGetProcAddress);

    LOAD_GL(glActiveTexture); LOAD_GL(glAttachShader); LOAD_GL(glBindAttribLocation); LOAD_GL(glBindBuffer);
    LOAD_GL(glBindFramebuffer); LOAD_GL(glBindRenderbuffer); LOAD_GL(glBindTexture);
    LOAD_GL(glBlendColor); LOAD_GL(glBlendEquation); LOAD_GL(glBlendFunc);
    LOAD_GL(glBufferData); LOAD_GL(glBufferSubData); LOAD_GL(glCheckFramebufferStatus);
    LOAD_GL(glClear); LOAD_GL(glClearColor); LOAD_GL(glClearDepthf); LOAD_GL(glClearStencil);
    LOAD_GL(glColorMask); LOAD_GL(glCompileShader);
    LOAD_GL(glCompressedTexImage2D); LOAD_GL(glCompressedTexSubImage2D); LOAD_GL(glCopyTexSubImage2D);
    LOAD_GL(glCreateProgram); LOAD_GL(glCreateShader); LOAD_GL(glCullFace);
    LOAD_GL(glDeleteBuffers); LOAD_GL(glDeleteFramebuffers); LOAD_GL(glDeleteProgram);
    LOAD_GL(glDeleteRenderbuffers); LOAD_GL(glDeleteShader); LOAD_GL(glDeleteTextures);
    LOAD_GL(glDepthFunc); LOAD_GL(glDepthMask); LOAD_GL(glDepthRangef);
    LOAD_GL(glDisable); LOAD_GL(glDisableVertexAttribArray); LOAD_GL(glDrawArrays);
    LOAD_GL(glDrawElements); LOAD_GL(glEnable); LOAD_GL(glEnableVertexAttribArray);
    LOAD_GL(glFlush); LOAD_GL(glFramebufferRenderbuffer); LOAD_GL(glFramebufferTexture2D);
    LOAD_GL(glFrontFace); LOAD_GL(glGenBuffers); LOAD_GL(glGenFramebuffers);
    LOAD_GL(glGenRenderbuffers); LOAD_GL(glGenTextures); LOAD_GL(glGenerateMipmap);
    LOAD_GL(glGetActiveAttrib); LOAD_GL(glGetActiveUniform); LOAD_GL(glGetAttribLocation);
    LOAD_GL(glGetError); LOAD_GL(glGetFloatv); LOAD_GL(glGetIntegerv); LOAD_GL(glIsEnabled);
    LOAD_GL(glGetVertexAttribiv); LOAD_GL(glGetVertexAttribPointerv);
    LOAD_GL(glGetProgramInfoLog); LOAD_GL(glGetProgramiv); LOAD_GL(glGetRenderbufferParameteriv);
    LOAD_GL(glGetShaderInfoLog); LOAD_GL(glGetShaderiv); LOAD_GL(glGetString);
    LOAD_GL(glGetUniformLocation); LOAD_GL(glLineWidth); LOAD_GL(glLinkProgram);
    LOAD_GL(glPixelStorei); LOAD_GL(glPolygonOffset); LOAD_GL(glReadPixels);
    LOAD_GL(glRenderbufferStorage); LOAD_GL(glSampleCoverage); LOAD_GL(glScissor);
    LOAD_GL(glShaderSource); LOAD_GL(glStencilFunc); LOAD_GL(glStencilMask);
    LOAD_GL(glStencilOp); LOAD_GL(glTexImage2D); LOAD_GL(glTexParameterf);
    LOAD_GL(glTexParameteri); LOAD_GL(glTexSubImage2D);
    LOAD_GL(glUniform1f); LOAD_GL(glUniform1fv); LOAD_GL(glUniform1i); LOAD_GL(glUniform1iv);
    LOAD_GL(glUniform2fv); LOAD_GL(glUniform2iv); LOAD_GL(glUniform3fv); LOAD_GL(glUniform3iv);
    LOAD_GL(glUniform4fv); LOAD_GL(glUniform4iv); LOAD_GL(glUniformMatrix4fv);
    LOAD_GL(glUseProgram); LOAD_GL(glVertexAttrib4f); LOAD_GL(glVertexAttribPointer);
    LOAD_GL(glViewport);
    p_glRenderbufferStorageMultisample = (void *)GetProcAddress(g_gles_mod, "glRenderbufferStorageMultisampleANGLE");
    if (!p_glRenderbufferStorageMultisample) p_glRenderbufferStorageMultisample = (void *)GetProcAddress(g_gles_mod, "glRenderbufferStorageMultisample");
    if (!p_glRenderbufferStorageMultisample && p_eglGetProcAddress) p_glRenderbufferStorageMultisample = (void *)p_eglGetProcAddress("glRenderbufferStorageMultisampleANGLE");
    p_glBlitFramebuffer = (void *)GetProcAddress(g_gles_mod, "glBlitFramebufferANGLE");
    if (!p_glBlitFramebuffer) p_glBlitFramebuffer = (void *)GetProcAddress(g_gles_mod, "glBlitFramebuffer");
    if (!p_glBlitFramebuffer && p_eglGetProcAddress) p_glBlitFramebuffer = (void *)p_eglGetProcAddress("glBlitFramebufferANGLE");
#undef LOAD_EGL
#undef LOAD_EGL_OPT
#undef LOAD_GL

    if (!g_headless) {
        WNDCLASSA wc = {0};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = wnd_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
        if (!wc.hIcon) wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = "Asphalt6HDWinClass";
        RegisterClassA(&wc);

        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        int has_mi = GetMonitorInfoA(select_target_monitor(NULL), &mi) != 0;

        DWORD style = WS_VISIBLE;
        int win_x = CW_USEDEFAULT, win_y = CW_USEDEFAULT, win_w = g_cfg_w, win_h = g_cfg_h;
        if (g_start_fullscreen && has_mi) {
            style |= WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
            win_x = (int)mi.rcMonitor.left;
            win_y = (int)mi.rcMonitor.top;
            win_w = (int)(mi.rcMonitor.right - mi.rcMonitor.left);
            win_h = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
            g_fullscreen = 1;
            res_set_window_size(win_w, win_h);
            update_guest_logical_size();
        } else {
            style |= WS_OVERLAPPEDWINDOW;
            int cw = g_cfg_w, ch = g_cfg_h;
            RECT rc;
            if (has_mi) {
                /* Native monitor preset in windowed mode would exceed the work area;
                   shrink to a centered 4:3 window that fits. */
                compute_toggle_windowed_size(&mi, &cw, &ch);
                compute_centered_window_rect(&mi, cw, ch, &rc);
            } else {
                rc.left = 0; rc.top = 0; rc.right = cw; rc.bottom = ch;
                AdjustWindowRect(&rc, style, FALSE);
            }
            win_x = has_mi ? (int)rc.left : CW_USEDEFAULT;
            win_y = has_mi ? (int)rc.top  : CW_USEDEFAULT;
            win_w = (int)(rc.right - rc.left);
            win_h = (int)(rc.bottom - rc.top);
            g_fullscreen = 0;
        }
        g_hwnd = CreateWindowA(wc.lpszClassName, title ? title : "Asphalt 6 HD", style,
                               win_x, win_y, win_w, win_h,
                               NULL, NULL, wc.hInstance, NULL);
        if (!g_hwnd) return -1;

        HICON hIconBig = (HICON)LoadImageA(wc.hInstance, MAKEINTRESOURCEA(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
        HICON hIconSmall = (HICON)LoadImageA(wc.hInstance, MAKEINTRESOURCEA(1), IMAGE_ICON, 16, 16, LR_SHARED);
        if (hIconBig) SendMessageA(g_hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIconBig);
        if (hIconSmall) SendMessageA(g_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIconSmall);

        RECT crect;
        if (GetClientRect(g_hwnd, &crect)) {
            int cw = (int)(crect.right - crect.left);
            int ch = (int)(crect.bottom - crect.top);
            if (cw >= 64 && ch >= 64) res_set_window_size(cw, ch);
        }
        update_guest_logical_size();
    } else {
        res_set_window_size(g_cfg_w, g_cfg_h);
        update_guest_logical_size();
    }

    g_egl_dpy = p_eglGetDisplay(g_headless ? NULL : (void *)GetDC(g_hwnd));
    if (!g_egl_dpy || !p_eglInitialize(g_egl_dpy, NULL, NULL)) {
        fprintf(stderr, "FATAL: eglInitialize failed\n");
        return -1;
    }

    EGLint cfg_attrs[] = {
        EGL_SURFACE_TYPE, g_headless ? EGL_PBUFFER_BIT : (EGL_WINDOW_BIT | EGL_PBUFFER_BIT),
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!p_eglChooseConfig(g_egl_dpy, cfg_attrs, &cfg, 1, &ncfg) || ncfg == 0) {
        fprintf(stderr, "FATAL: eglChooseConfig failed\n");
        return -1;
    }
    g_egl_cfg = cfg;

    if (g_headless) {
        EGLint pb_attrs[] = { EGL_WIDTH, res_win_width(), EGL_HEIGHT, res_win_height(), EGL_NONE };
        g_egl_surf = p_eglCreatePbufferSurface(g_egl_dpy, cfg, pb_attrs);
    } else {
        g_egl_surf = p_eglCreateWindowSurface(g_egl_dpy, cfg, g_hwnd, NULL);
    }
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    g_egl_ctx = p_eglCreateContext(g_egl_dpy, cfg, NULL, ctx_attrs);
    if (!g_egl_surf || !g_egl_ctx || !p_eglMakeCurrent(g_egl_dpy, g_egl_surf, g_egl_surf, g_egl_ctx)) {
        fprintf(stderr, "FATAL: ANGLE GLES2 context bind failed\n");
        return -1;
    }
    gl_win32_set_vsync(video_get_initial_vsync());

    /* Query hardware limits (renderbuffer max size + anisotropic filtering) */
    int32_t max_rb = 4096, max_tex = 4096;
    p_glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_rb);
    p_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    if (max_tex < max_rb) max_rb = max_tex;
    res_set_max_rb(max_rb);

    if (p_glGetFloatv && p_glGetError) {
        while (p_glGetError() != 0) {}
        float aniso = 1.0f;
        p_glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &aniso);
        if (p_glGetError() == 0 && aniso >= 1.0f && aniso <= 64.0f) {
            g_max_aniso = aniso;
        }
    }

    /* Create dynamic resolution virtual portrait FBO */
    g_cur_rb_w = res_render_width();
    g_cur_rb_h = res_render_height();
    uint32_t init_filt = (g_cur_rb_w == g_resolution.vp_h && g_cur_rb_h == g_resolution.vp_w) ? GL_NEAREST : GL_LINEAR;
    p_glGenTextures(1, &g_virt_tex);
    p_glBindTexture(GL_TEXTURE_2D, g_virt_tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (int32_t)init_filt);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (int32_t)init_filt);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_cur_rb_w, g_cur_rb_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glBindTexture(GL_TEXTURE_2D, 0);

    p_glGenRenderbuffers(1, &g_virt_ds_rbo);
    p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_ds_rbo);
    p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, g_cur_rb_w, g_cur_rb_h);
    p_glBindRenderbuffer(GL_RENDERBUFFER, 0);

    p_glGenFramebuffers(1, &g_virt_fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, g_virt_fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_virt_tex, 0);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_virt_ds_rbo);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_virt_ds_rbo);
    uint32_t fbst = p_glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fbst != GL_FRAMEBUFFER_COMPLETE) {
        g_has_packed_ds = 0;
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
        p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_ds_rbo);
        p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, g_cur_rb_w, g_cur_rb_h);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_virt_ds_rbo);
        fbst = p_glCheckFramebufferStatus(GL_FRAMEBUFFER);
    }
    if (fbst != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FATAL: virtual iPad FBO incomplete status=0x%x\n", fbst);
        return -1;
    }

    /* Hardware MSAA virtual FBO: default 4x MSAA even with 4x SSAA for crisp edges (override ASPHALT6_MSAA=0..8) */
    g_msaa_samples = 0;
    if (g_has_packed_ds && p_glRenderbufferStorageMultisample && p_glBlitFramebuffer) {
        int want_msaa = 4;
        const char *em = getenv("ASPHALT6_MSAA");
        if (em && *em) want_msaa = atoi(em);
        int32_t max_samp = 0;
        if (p_glGetError) while (p_glGetError() != 0) {}
        p_glGetIntegerv(GL_MAX_SAMPLES_ANGLE, &max_samp);
        if (p_glGetError && p_glGetError() != 0) max_samp = 0;
        if (want_msaa > max_samp) want_msaa = max_samp;
        if (want_msaa >= 2) {
            p_glGenRenderbuffers(1, &g_virt_msaa_color_rbo);
            p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_msaa_color_rbo);
            p_glRenderbufferStorageMultisample(GL_RENDERBUFFER, want_msaa, GL_RGBA8_OES, g_cur_rb_w, g_cur_rb_h);

            p_glGenRenderbuffers(1, &g_virt_msaa_ds_rbo);
            p_glBindRenderbuffer(GL_RENDERBUFFER, g_virt_msaa_ds_rbo);
            p_glRenderbufferStorageMultisample(GL_RENDERBUFFER, want_msaa, GL_DEPTH24_STENCIL8_OES, g_cur_rb_w, g_cur_rb_h);
            p_glBindRenderbuffer(GL_RENDERBUFFER, 0);

            p_glGenFramebuffers(1, &g_virt_msaa_fbo);
            p_glBindFramebuffer(GL_FRAMEBUFFER, g_virt_msaa_fbo);
            p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_virt_msaa_color_rbo);
            p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_virt_msaa_ds_rbo);
            p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_virt_msaa_ds_rbo);
            if (p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
                (!p_glGetError || p_glGetError() == 0)) {
                g_msaa_samples = want_msaa;
            } else {
                p_glBindFramebuffer(GL_FRAMEBUFFER, g_virt_fbo);
                p_glDeleteFramebuffers(1, &g_virt_msaa_fbo);
                p_glDeleteRenderbuffers(1, &g_virt_msaa_color_rbo);
                p_glDeleteRenderbuffers(1, &g_virt_msaa_ds_rbo);
                g_virt_msaa_fbo = 0;
                g_virt_msaa_color_rbo = 0;
                g_virt_msaa_ds_rbo = 0;
            }
        }
    }
    p_glBindFramebuffer(GL_FRAMEBUFFER, virt_draw_fbo());

    static const char *vs_src =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n";
    static const char *fs_src =
        "precision highp float;\n"
        "varying vec2 v_uv;\n"
        "uniform sampler2D u_tex;\n"
        "uniform vec2 u_texel;\n"
        "uniform float u_ss_tap;\n"
        "void main() {\n"
        "    if (u_ss_tap <= 0.0) {\n"
        "        gl_FragColor = texture2D(u_tex, v_uv);\n"
        "    } else {\n"
        "        vec2 d = u_texel * (0.75 * u_ss_tap);\n"
        "        vec4 ctr = texture2D(u_tex, v_uv);\n"
        "        vec4 q = texture2D(u_tex, v_uv + vec2(-d.x, -d.y))\n"
        "               + texture2D(u_tex, v_uv + vec2( d.x, -d.y))\n"
        "               + texture2D(u_tex, v_uv + vec2(-d.x,  d.y))\n"
        "               + texture2D(u_tex, v_uv + vec2( d.x,  d.y));\n"
        "        vec4 avg = q * 0.25;\n"
        "        vec4 wide = texture2D(u_tex, v_uv + vec2(-1.75 * d.x, 0.0))\n"
        "                  + texture2D(u_tex, v_uv + vec2( 1.75 * d.x, 0.0))\n"
        "                  + texture2D(u_tex, v_uv + vec2(0.0, -1.75 * d.y))\n"
        "                  + texture2D(u_tex, v_uv + vec2(0.0,  1.75 * d.y));\n"
        "        vec4 base = mix(avg, ctr, 0.30);\n"
        "        vec3 sharp = clamp((base.rgb - wide.rgb * 0.25) * 0.35, -0.07, 0.07);\n"
        "        gl_FragColor = vec4(clamp(base.rgb + sharp, 0.0, 1.0), base.a);\n"
        "    }\n"
        "}\n";
    uint32_t vs = p_glCreateShader(GL_VERTEX_SHADER);
    uint32_t fs = p_glCreateShader(GL_FRAGMENT_SHADER);
    p_glShaderSource(vs, 1, &vs_src, NULL);
    p_glShaderSource(fs, 1, &fs_src, NULL);
    p_glCompileShader(vs);
    p_glCompileShader(fs);
    g_blit_prog = p_glCreateProgram();
    p_glAttachShader(g_blit_prog, vs);
    p_glAttachShader(g_blit_prog, fs);
    if (p_glBindAttribLocation) {
        p_glBindAttribLocation(g_blit_prog, 0, "a_pos");
        p_glBindAttribLocation(g_blit_prog, 1, "a_uv");
    }
    p_glLinkProgram(g_blit_prog);
    g_blit_tex_loc = p_glGetUniformLocation(g_blit_prog, "u_tex");
    g_blit_texel_loc = p_glGetUniformLocation(g_blit_prog, "u_texel");
    g_blit_sstap_loc = p_glGetUniformLocation(g_blit_prog, "u_ss_tap");
    p_glDeleteShader(vs);
    p_glDeleteShader(fs);

    /* Asphalt 6 portrait FBO is oriented opposite to Fast Five: rotate 180 deg vs Fast Five blit */
    static const float quad_verts[16] = {
        -1.0f,  1.0f,  1.0f, 1.0f,
         1.0f,  1.0f,  1.0f, 0.0f,
        -1.0f, -1.0f,  0.0f, 1.0f,
         1.0f, -1.0f,  0.0f, 0.0f
    };
    p_glGenBuffers(1, &g_blit_vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_blit_vbo);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(quad_verts), quad_verts, 0x88E4 /* GL_STATIC_DRAW */);
    p_glBindBuffer(GL_ARRAY_BUFFER, 0);
    pe_copy_init();

    fprintf(stderr, "[GL] Ready win=%dx%d fbo=%dx%d msaa=%dx fullscreen=%d max_rb=%d max_aniso=%.0fx\n",
            res_win_width(), res_win_height(), g_cur_rb_w, g_cur_rb_h,
            g_msaa_samples, g_fullscreen, max_rb, g_max_aniso);
    fflush(stderr);
    return 0;
}

void gl_win32_shutdown(void) {
    if (g_egl_dpy && p_eglTerminate) p_eglTerminate(g_egl_dpy);
    if (g_hwnd) DestroyWindow(g_hwnd);
}

static void save_ppm_capture(int frame_idx) {
    int cw = res_win_width();
    int ch = res_win_height();
    if (!g_capture_dir[0] || !p_glReadPixels || cw <= 0 || ch <= 0) return;
    uint8_t *px = (uint8_t *)malloc((size_t)cw * (size_t)ch * 4u);
    if (!px) return;
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    p_glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, px);
    char fname[MAX_PATH + 32];
    snprintf(fname, sizeof(fname), "%s\\frame_%04d.ppm", g_capture_dir, frame_idx);
    FILE *fp = fopen(fname, "wb");
    if (fp) {
        fprintf(fp, "P6\n%d %d\n255\n", cw, ch);
        for (int y = ch - 1; y >= 0; y--) {
            const uint8_t *row = px + (size_t)y * (size_t)cw * 4u;
            for (int x = 0; x < cw; x++) {
                fwrite(row + x * 4, 1, 3, fp);
            }
        }
        fclose(fp);
    }
    free(px);
}

static void resolve_virt_msaa_if_needed(void) {
    if (!g_virt_msaa_fbo || g_msaa_samples < 2 || !p_glBlitFramebuffer) return;
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER_ANGLE, g_virt_msaa_fbo);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER_ANGLE, g_virt_fbo);
    p_glBlitFramebuffer(0, 0, g_cur_rb_w, g_cur_rb_h,
                        0, 0, g_cur_rb_w, g_cur_rb_h,
                        GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

static void blit_virtual_to_screen(void) {
    if (!g_virt_tex || !g_blit_prog || !g_blit_vbo) return;
    int32_t prev_prog = 0, prev_vbo = 0, prev_active = GL_TEXTURE0, prev_tex = 0;
    int32_t prev_vp[4] = {0}, prev_sc[4] = {0}, prev_cm[4] = {1, 1, 1, 1};
    float prev_clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
    uint8_t en_dp = p_glIsEnabled ? p_glIsEnabled(GL_DEPTH_TEST) : 0;
    uint8_t en_st = p_glIsEnabled ? p_glIsEnabled(GL_STENCIL_TEST) : 0;
    uint8_t en_cu = p_glIsEnabled ? p_glIsEnabled(GL_CULL_FACE) : 0;
    uint8_t en_bl = p_glIsEnabled ? p_glIsEnabled(GL_BLEND) : 0;
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    p_glGetIntegerv(GL_VIEWPORT, prev_vp);
    p_glGetIntegerv(GL_SCISSOR_BOX, prev_sc);
    p_glGetIntegerv(GL_COLOR_WRITEMASK, prev_cm);
    if (p_glGetFloatv) p_glGetFloatv(GL_COLOR_CLEAR_VALUE, prev_clear);

    SavedAttrib saved[8] = {0};
    for (uint32_t i = 0; i < 8; i++) {
        if (p_glGetVertexAttribiv) {
            p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &saved[i].enabled);
            if (i < 2) {
                p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &saved[i].size);
                p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &saved[i].stride);
                p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &saved[i].type);
                p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &saved[i].norm);
                p_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &saved[i].buf);
                if (p_glGetVertexAttribPointerv) p_glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &saved[i].ptr);
            }
        }
        p_glDisableVertexAttribArray(i);
    }

    int ww = res_win_width(), wh = res_win_height();
    p_glDisable(GL_SCISSOR_TEST);
    resolve_virt_msaa_if_needed();
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    p_glDisable(GL_DEPTH_TEST);
    p_glDisable(GL_STENCIL_TEST);
    p_glDisable(GL_CULL_FACE);
    p_glDisable(GL_BLEND);
    p_glColorMask(1, 1, 1, 1);

    /* Clear full window to solid black for clean letterbox/pillarbox margins */
    p_glViewport(0, 0, ww, wh);
    p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    p_glClear(GL_COLOR_BUFFER_BIT);
    p_glClearColor(prev_clear[0], prev_clear[1], prev_clear[2], prev_clear[3]);

    /* Draw virtual FBO into active aspect-corrected viewport */
    p_glViewport(g_resolution.vp_x, g_resolution.vp_y_gl, g_resolution.vp_w, g_resolution.vp_h);

    p_glUseProgram(g_blit_prog);
    p_glActiveTexture(GL_TEXTURE0);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    p_glBindTexture(GL_TEXTURE_2D, g_virt_tex);
    if (g_blit_tex_loc >= 0) p_glUniform1i(g_blit_tex_loc, 0);
    if (g_blit_texel_loc >= 0 && g_cur_rb_w > 0 && g_cur_rb_h > 0 && p_glUniform2fv) {
        float tx[2] = { 1.0f / (float)g_cur_rb_w, 1.0f / (float)g_cur_rb_h };
        p_glUniform2fv(g_blit_texel_loc, 1, tx);
    }
    if (g_blit_sstap_loc >= 0 && p_glUniform1f) {
        float ratio = (g_resolution.vp_h > 0) ? ((float)g_cur_rb_w / (float)g_resolution.vp_h) : 1.0f;
        float ss_tap = (ratio >= 3.5f) ? 1.0f : ((ratio >= 2.5f) ? 0.75f : 0.0f);
        p_glUniform1f(g_blit_sstap_loc, ss_tap);
    }

    p_glBindBuffer(GL_ARRAY_BUFFER, g_blit_vbo);
    p_glEnableVertexAttribArray(0);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, (const void *)0);
    p_glEnableVertexAttribArray(1);
    p_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, (const void *)(uintptr_t)8);
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    p_glBindTexture(GL_TEXTURE_2D, (uint32_t)prev_tex);
    p_glActiveTexture((uint32_t)prev_active);
    for (uint32_t i = 0; i < 2; i++) {
        if (saved[i].size >= 1 && saved[i].size <= 4 && saved[i].type) {
            p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)saved[i].buf);
            p_glVertexAttribPointer(i, saved[i].size, (uint32_t)saved[i].type, (uint8_t)saved[i].norm, saved[i].stride, saved[i].ptr);
        }
        if (saved[i].enabled) p_glEnableVertexAttribArray(i);
        else p_glDisableVertexAttribArray(i);
    }
    for (uint32_t i = 2; i < 8; i++) {
        if (saved[i].enabled) p_glEnableVertexAttribArray(i);
    }
    p_glBindBuffer(GL_ARRAY_BUFFER, (uint32_t)prev_vbo);
    p_glUseProgram((uint32_t)prev_prog);
    p_glColorMask((uint8_t)prev_cm[0], (uint8_t)prev_cm[1], (uint8_t)prev_cm[2], (uint8_t)prev_cm[3]);
    if (en_sc) p_glEnable(GL_SCISSOR_TEST); else p_glDisable(GL_SCISSOR_TEST);
    if (en_dp) p_glEnable(GL_DEPTH_TEST); else p_glDisable(GL_DEPTH_TEST);
    if (en_st) p_glEnable(GL_STENCIL_TEST); else p_glDisable(GL_STENCIL_TEST);
    if (en_cu) p_glEnable(GL_CULL_FACE); else p_glDisable(GL_CULL_FACE);
    if (en_bl) p_glEnable(GL_BLEND); else p_glDisable(GL_BLEND);
    p_glScissor(prev_sc[0], prev_sc[1], prev_sc[2], prev_sc[3]);
    p_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    uint32_t restore_fb = (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo) ? virt_draw_fbo() : g_bound_fbo;
    p_glBindFramebuffer(GL_FRAMEBUFFER, restore_fb);
}

static int g_gl_log = -1;
static void dump_tex_ppm(int tex_id, int lvl, int w, int h, const uint8_t *rgba);

void gl_win32_swap(void) {
    g_frame_count++;
    blit_virtual_to_screen();
    pc_ui_render();
    g_pe_frame_had_rt = 0;
    g_pe_r_updated = 0;
    if (g_capture_dir[0] && (g_frame_count <= 5 || (g_frame_count % (uint32_t)g_capture_step == 0))) {
        save_ppm_capture((int)g_frame_count);
    }
    {
        uint32_t restore_fb = (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo) ? virt_draw_fbo() : g_bound_fbo;
        p_glBindFramebuffer(GL_FRAMEBUFFER, restore_fb);
    }
    if (g_egl_dpy && g_egl_surf && p_eglSwapBuffers) {
        p_eglSwapBuffers(g_egl_dpy, g_egl_surf);
    }
    if (!g_headless && (g_touch_cb || g_key_cb)) {
        gl_win32_poll_events(g_touch_cb, g_key_cb);
    }
    if (!g_headless && p_eglQuerySurface && g_egl_dpy && g_egl_surf) {
        EGLint sw = 0, sh = 0;
        p_eglQuerySurface(g_egl_dpy, g_egl_surf, EGL_WIDTH, &sw);
        p_eglQuerySurface(g_egl_dpy, g_egl_surf, EGL_HEIGHT, &sh);
        if (sw >= 64 && sh >= 64 && (sw != res_win_width() || sh != res_win_height())) {
            res_set_window_size((int)sw, (int)sh);
            g_fbo_dirty = 1;
        }
    }
    if (g_fbo_dirty) {
        ensure_virt_fbo_size();
    }
    if (!g_headless || getenv("ASPHALT6_HEADLESS_PACE")) {
        video_pace_frame();
    }
    if (g_max_frames > 0 && (int)g_frame_count >= g_max_frames) {
        g_should_quit = 1;
        fprintf(stderr, "[GL] Reached max_frames=%d, exiting cleanly\n", g_max_frames);
        fflush(stderr);
        audio_win32_shutdown();
        gl_win32_shutdown();
        exit(0);
    }
}

int gl_win32_poll_events(TouchEventCb touch_cb, KeyEventCb key_cb) {
    g_touch_cb = touch_cb;
    g_key_cb = key_cb;
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) g_should_quit = 1;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return !g_should_quit;
}

void gl_win32_get_size(int *w, int *h) {
    update_guest_logical_size();
    if (w) *w = g_guest_w;
    if (h) *h = g_guest_h;
}

uint32_t gl_win32_frame_count(void) { return g_frame_count; }

void gl_win32_bind_drawable_rbo(uint32_t target, int *out_w, int *out_h) {
    (void)target;
    g_screen_rbo = g_bound_rbo;
    update_guest_logical_size();
    if (out_w) *out_w = g_guest_w;
    if (out_h) *out_h = g_guest_h;
}

void gl_win32_set_renderbuffer_storage(uint32_t target) {
    (void)target;
}

/* ARM softfp arg helpers */
static inline float arg_f(Cpu *c, uint8_t *mem, int idx) {
    uint32_t raw = (idx < 4) ? (&c->r0)[idx] : ld4(mem, c->sp + (uint32_t)(idx - 4) * 4u);
    return u32_to_f32(raw);
}
static inline uint32_t arg_u(Cpu *c, uint8_t *mem, int idx) {
    return (idx < 4) ? (&c->r0)[idx] : ld4(mem, c->sp + (uint32_t)(idx - 4) * 4u);
}
static inline int32_t arg_i(Cpu *c, uint8_t *mem, int idx) {
    return (int32_t)arg_u(c, mem, idx);
}
static inline const void *arg_ptr(Cpu *c, uint8_t *mem, int idx) {
    uint32_t va = arg_u(c, mem, idx);
    return va ? (const void *)(mem + va) : NULL;
}
static inline void *arg_mut(Cpu *c, uint8_t *mem, int idx) {
    uint32_t va = arg_u(c, mem, idx);
    return va ? (void *)(mem + va) : NULL;
}

static uint32_t guest_str_cached(uint8_t *mem, uint32_t *slot, const char *s) {
    if (!*slot) *slot = guest_strdup(mem, s);
    return *slot;
}

static char *g_last_shader_src[512];
static void ensure_gl_log(void) {
    if (g_gl_log < 0) {
        const char *e = getenv("FF_GL_LOG");
        g_gl_log = (e && *e && *e != '0') ? atoi(e) : 0;
    }
}

static void dump_tex_ppm(int tex_id, int lvl, int w, int h, const uint8_t *rgba) {
    const char *dir = getenv("FF_TEX_DUMP");
    if (!dir || !*dir || lvl != 0 || !rgba || w <= 0 || h <= 0) return;
    CreateDirectoryA(dir, NULL);
    char fn[MAX_PATH + 32];
    snprintf(fn, sizeof(fn), "%s\\tex_%03d_%dx%d.ppm", dir, tex_id, w, h);
    FILE *fp = fopen(fn, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) fwrite(rgba + i * 4, 1, 3, fp);
    fclose(fp);
}

/* Convert guest BGRA/BGR UNSIGNED_BYTE uploads into RGBA/RGB for desktop ANGLE ES2 */
static uint8_t *convert_bgra_pixels(const void *px, int32_t w, int32_t h,
                                    int32_t *internalformat, uint32_t *format, uint32_t type) {
    uint32_t orig_fmt = *format;
    if (internalformat) {
        if (*internalformat == (int32_t)GL_BGRA_EXT) *internalformat = (int32_t)GL_RGBA;
        else if (*internalformat == (int32_t)GL_BGR_EXT) *internalformat = (int32_t)GL_RGB;
    }
    if (orig_fmt == GL_BGRA_EXT) *format = GL_RGBA;
    else if (orig_fmt == GL_BGR_EXT) *format = GL_RGB;

    if ((orig_fmt != GL_BGRA_EXT && orig_fmt != GL_BGR_EXT) ||
        type != GL_UNSIGNED_BYTE || w <= 0 || h <= 0 || w > 4096 || h > 4096 || !px) {
        return NULL;
    }

    size_t bpp = (orig_fmt == GL_BGRA_EXT) ? 4u : 3u;
    size_t align = (g_unpack_alignment > 1) ? (size_t)g_unpack_alignment : 1u;
    size_t row_bytes = (size_t)w * bpp;
    size_t stride = (row_bytes + align - 1u) & ~(align - 1u);
    size_t total = (size_t)h * stride;
    const uint8_t *src = (const uint8_t *)px;
    uint8_t *dst = (uint8_t *)malloc(total);
    if (!dst) return NULL;

    for (int32_t y = 0; y < h; y++) {
        const uint8_t *sr = src + (size_t)y * stride;
        uint8_t *dr = dst + (size_t)y * stride;
        for (int32_t x = 0; x < w; x++) {
            size_t o = (size_t)x * bpp;
            dr[o + 0] = sr[o + 2];
            dr[o + 1] = sr[o + 1];
            dr[o + 2] = sr[o + 0];
            if (bpp == 4u) dr[o + 3] = sr[o + 3];
        }
    }
    return dst;
}

static uint32_t g_cur_prog = 0;

int gl_win32_dispatch(Cpu *c, uint8_t *mem, const char *sym) {
    if (strncmp(sym, "_gl", 3) != 0) return 0;
    ensure_gl_log();
    const char *fn = sym + 1; /* skip leading Mach-O underscore */

    if (strcmp(fn, "glActiveTexture") == 0) {
        uint32_t tu = arg_u(c, mem, 0);
        if (tu >= GL_TEXTURE0 && tu < GL_TEXTURE0 + 16u) g_active_tex_unit = tu - GL_TEXTURE0;
        p_glActiveTexture(tu);
        return 1;
    }
    if (strcmp(fn, "glAttachShader") == 0) {
        uint32_t pr = arg_u(c, mem, 0), sh = arg_u(c, mem, 1);
        if (sh < 4096u && pr < 4096u && g_shader_ref[sh]) g_prog_ref[pr] = 1;
        p_glAttachShader(pr, sh);
        return 1;
    }
    if (strcmp(fn, "glBindBuffer") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), buf = arg_u(c, mem, 1);
        if (tgt == GL_ARRAY_BUFFER) g_bound_vbo = buf;
        else if (tgt == GL_ELEMENT_ARRAY_BUFFER) g_bound_ibo = buf;
        p_glBindBuffer(tgt, buf);
        return 1;
    }
    if (strcmp(fn, "glBindFramebuffer") == 0 || strcmp(fn, "glBindFramebufferOES") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), fb = arg_u(c, mem, 1);
        FboMeta *old_sf = fbo_meta_find(g_bound_fbo, 0);
        if (old_sf && old_sf->active && fb != g_bound_fbo) {
            if (!g_pe_r_updated) {
                pe_commit_special_fbo(old_sf);
                g_pe_r_updated = 1;
            }
        }
        g_bound_fbo = fb;
        if (fb != 0 && fb != g_screen_fbo) try_activate_special_fbo(fb);
        FboMeta *new_sf = (fb != 0 && fb != g_screen_fbo) ? fbo_meta_find(fb, 0) : NULL;
        if (new_sf && new_sf->active) {
            new_sf->last_frame = g_frame_count;
            g_pe_frame_had_rt = 1;
        }
        uint32_t real_fb = (fb == 0 || fb == g_screen_fbo) ? virt_draw_fbo()
                         : ((new_sf && new_sf->active) ? new_sf->pe_fbo : fb);
        if (g_gl_log && g_frame_count < 10)
            fprintf(stderr, "[GL] frame=%u BindFBO(%u -> %u) screen=%u vp=(%d,%d,%d,%d)\n", g_frame_count, fb, real_fb, g_screen_fbo, g_guest_vp[0], g_guest_vp[1], g_guest_vp[2], g_guest_vp[3]);
        p_glBindFramebuffer(tgt, real_fb);
        apply_active_viewport_scissor();
        return 1;
    }
    if (strcmp(fn, "glBindRenderbuffer") == 0 || strcmp(fn, "glBindRenderbufferOES") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), rb = arg_u(c, mem, 1);
        g_bound_rbo = rb;
        if (rb != g_screen_rbo && rb != g_depth_rbo) p_glBindRenderbuffer(tgt, rb);
        return 1;
    }
    if (strcmp(fn, "glBindTexture") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), tid = arg_u(c, mem, 1);
        uint32_t phys_tid = tid;
        if (tgt == GL_TEXTURE_2D && tid) {
            for (int i = 0; i < MAX_FBO_META; i++) {
                if (g_fbo_meta[i].active && g_fbo_meta[i].tex == tid) {
                    FboMeta *m = &g_fbo_meta[i];
                    /* A virtualized PostEffects RT is bound every other race frame;
                     * if its FBO has not been used for several frames, the texture id
                     * has been recycled for normal menu/UI use. Drop the hidden RT so
                     * imports sample the real guest texture instead of the stale race
                     * snapshot. Keeping id/tex lets it re-activate if the race binds
                     * the same RT again later. */
                    if ((uint32_t)(g_frame_count - m->last_frame) > 8u) {
                        fbo_meta_deactivate(m);
                        break;
                    }
                    phys_tid = ((g_active_tex_unit & 15u) == 2u) ? m->r_tex : m->pe_tex;
                    break;
                }
            }
        }
        if (tgt == GL_TEXTURE_2D) g_bound_tex_units[g_active_tex_unit & 15u] = tid;
        p_glBindTexture(tgt, phys_tid);
        if (tgt == GL_TEXTURE_2D && tid > 0 && tid < MAX_TRACKED_BUFS &&
            g_tex_mip_filter[tid] && g_max_aniso >= 1.5f && p_glTexParameterf) {
            int cur_a = video_get_anisotropy();
            if ((uint8_t)cur_a != g_tex_aniso_val[tid]) {
                float want = (float)cur_a;
                if (want > g_max_aniso) want = g_max_aniso;
                if (want < 1.0f) want = 1.0f;
                p_glTexParameterf(tgt, GL_TEXTURE_MAX_ANISOTROPY_EXT, want);
                g_tex_aniso_val[tid] = (uint8_t)cur_a;
            }
        }
        return 1;
    }
    if (strcmp(fn, "glBlendColor") == 0) { p_glBlendColor(arg_f(c, mem, 0), arg_f(c, mem, 1), arg_f(c, mem, 2), arg_f(c, mem, 3)); return 1; }
    if (strcmp(fn, "glBlendEquation") == 0) { p_glBlendEquation(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glBlendFunc") == 0) { p_glBlendFunc(arg_u(c, mem, 0), arg_u(c, mem, 1)); return 1; }
    if (strcmp(fn, "glBufferData") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), sz = arg_u(c, mem, 1);
        uint32_t bid = (tgt == GL_ARRAY_BUFFER) ? g_bound_vbo : g_bound_ibo;
        if (bid < MAX_TRACKED_BUFS) g_buf_sizes[bid] = sz;
        p_glBufferData(tgt, (intptr_t)sz, arg_ptr(c, mem, 2), arg_u(c, mem, 3));
        return 1;
    }
    if (strcmp(fn, "glBufferSubData") == 0) { p_glBufferSubData(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_i(c, mem, 2), arg_ptr(c, mem, 3)); return 1; }
    if (strcmp(fn, "glCheckFramebufferStatus") == 0 || strcmp(fn, "glCheckFramebufferStatusOES") == 0) {
        FboMeta *sf = fbo_meta_find(g_bound_fbo, 0);
        if (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo || (sf && sf->active)) c->r0 = GL_FRAMEBUFFER_COMPLETE;
        else c->r0 = p_glCheckFramebufferStatus(arg_u(c, mem, 0));
        return 1;
    }
    if (strcmp(fn, "glClear") == 0) {
        uint32_t mask = arg_u(c, mem, 0);
        if (g_fbo_dirty && (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo)) ensure_virt_fbo_size();
        if (g_gl_log && g_frame_count < 10) fprintf(stderr, "[GL] frame=%u Clear(0x%x) fbo=%u\n", g_frame_count, mask, g_bound_fbo);
        p_glClear(mask);
        return 1;
    }
    if (strcmp(fn, "glClearColor") == 0) {
        float r = arg_f(c, mem, 0), g = arg_f(c, mem, 1), b = arg_f(c, mem, 2), a = arg_f(c, mem, 3);
        if (g_gl_log && g_frame_count < 10) fprintf(stderr, "[GL] ClearColor(%.2f,%.2f,%.2f,%.2f)\n", r, g, b, a);
        p_glClearColor(r, g, b, a);
        return 1;
    }
    if (strcmp(fn, "glClearDepthf") == 0) { p_glClearDepthf(arg_f(c, mem, 0)); return 1; }
    if (strcmp(fn, "glClearStencil") == 0) { p_glClearStencil(arg_i(c, mem, 0)); return 1; }
    if (strcmp(fn, "glColorMask") == 0) { p_glColorMask((uint8_t)arg_u(c, mem, 0), (uint8_t)arg_u(c, mem, 1), (uint8_t)arg_u(c, mem, 2), (uint8_t)arg_u(c, mem, 3)); return 1; }
    if (strcmp(fn, "glCompileShader") == 0) {
        uint32_t sh = arg_u(c, mem, 0);
        p_glCompileShader(sh);
        int32_t ok = 0; p_glGetShaderiv(sh, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
        if (!ok || g_gl_log) {
            char logbuf[512] = {0}; int32_t ll = 0;
            p_glGetShaderInfoLog(sh, sizeof(logbuf), &ll, logbuf);
            if (!ok) {
                fprintf(stderr, "[GL] CompileShader(%u) ok=%d log=%s\n--- SRC %u ---\n%s\n--- END SRC ---\n",
                        sh, ok, logbuf, sh, (sh < 512 && g_last_shader_src[sh]) ? g_last_shader_src[sh] : "");
                fflush(stderr);
            }
        }
        return 1;
    }
    if (strcmp(fn, "glCompressedTexImage2D") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), fmt = arg_u(c, mem, 2);
        int32_t lvl = arg_i(c, mem, 1), w = arg_i(c, mem, 3), h = arg_i(c, mem, 4), brd = arg_i(c, mem, 5), img_sz = arg_i(c, mem, 6);
        const uint8_t *raw = (const uint8_t *)arg_ptr(c, mem, 7);
        int32_t cur_tex = 0; p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &cur_tex);
        if (fmt >= GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG && fmt <= GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG && raw) {
            int is2 = (fmt == GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG || fmt == GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG);
            int hasA = (fmt == GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG || fmt == GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG);
            uint8_t *rgba = decode_pvrtc(raw, w, h, is2, hasA);
            if (rgba) {
                dump_tex_ppm(cur_tex, lvl, w, h, rgba);
                p_glTexImage2D(tgt, lvl, GL_RGBA, w, h, brd, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
                free(rgba);
            }
        } else if (p_glCompressedTexImage2D) {
            p_glCompressedTexImage2D(tgt, lvl, fmt, w, h, brd, img_sz, raw);
        }
        uint32_t err = p_glGetError ? p_glGetError() : 0;
        if (g_gl_log >= 2 || err) {
            fprintf(stderr, "[GL_CTEX] tid=%lu tex=%d tgt=0x%x lvl=%d fmt=0x%x %dx%d sz=%d err=0x%x\n",
                    (unsigned long)GetCurrentThreadId(), cur_tex, tgt, lvl, fmt, w, h, img_sz, err);
        }
        return 1;
    }
    if (strcmp(fn, "glCompressedTexSubImage2D") == 0) {
        if (p_glCompressedTexSubImage2D)
            p_glCompressedTexSubImage2D(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_i(c, mem, 2), arg_i(c, mem, 3), arg_i(c, mem, 4), arg_i(c, mem, 5), arg_u(c, mem, 6), arg_i(c, mem, 7), arg_ptr(c, mem, 8));
        return 1;
    }
    if (strcmp(fn, "glCopyTexSubImage2D") == 0) {
        int on_screen = (g_virt_msaa_fbo && (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo));
        if (on_screen) {
            uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
            if (en_sc) p_glDisable(GL_SCISSOR_TEST);
            resolve_virt_msaa_if_needed();
            if (en_sc) p_glEnable(GL_SCISSOR_TEST);
            p_glBindFramebuffer(GL_FRAMEBUFFER, g_virt_fbo);
        }
        p_glCopyTexSubImage2D(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_i(c, mem, 2), arg_i(c, mem, 3), arg_i(c, mem, 4), arg_i(c, mem, 5), arg_i(c, mem, 6), arg_i(c, mem, 7));
        if (on_screen) p_glBindFramebuffer(GL_FRAMEBUFFER, virt_draw_fbo());
        return 1;
    }
    if (strcmp(fn, "glCreateProgram") == 0) { c->r0 = p_glCreateProgram(); return 1; }
    if (strcmp(fn, "glCreateShader") == 0) { c->r0 = p_glCreateShader(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glCullFace") == 0) { p_glCullFace(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDeleteBuffers") == 0) { p_glDeleteBuffers(arg_i(c, mem, 0), (const uint32_t *)arg_ptr(c, mem, 1)); return 1; }
    if (strcmp(fn, "glDeleteFramebuffers") == 0 || strcmp(fn, "glDeleteFramebuffersOES") == 0) {
        int32_t n = arg_i(c, mem, 0);
        const uint32_t *ids = (const uint32_t *)arg_ptr(c, mem, 1);
        if (n > 0 && ids) {
            for (int32_t i = 0; i < n; i++) {
                uint32_t id = ids[i];
                FboMeta *fm = fbo_meta_find(id, 0);
                if (fm) fbo_meta_release(fm);
                rtt_track_remove(g_rtt_fbos, id);
                if (g_screen_fbo == id) g_screen_fbo = 0;
            }
        }
        p_glDeleteFramebuffers(n, ids);
        return 1;
    }
    if (strcmp(fn, "glDeleteProgram") == 0) { p_glDeleteProgram(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDeleteRenderbuffers") == 0 || strcmp(fn, "glDeleteRenderbuffersOES") == 0) {
        int32_t n = arg_i(c, mem, 0);
        const uint32_t *ids = (const uint32_t *)arg_ptr(c, mem, 1);
        if (n > 0 && ids) {
            for (int32_t i = 0; i < n; i++) {
                uint32_t id = ids[i];
                rtt_track_remove(g_rtt_rbos, id);
                if (g_depth_rbo == id) g_depth_rbo = 0;
                if (g_screen_rbo == id) g_screen_rbo = 0;
            }
        }
        p_glDeleteRenderbuffers(n, ids);
        return 1;
    }
    if (strcmp(fn, "glDeleteShader") == 0) { p_glDeleteShader(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDeleteTextures") == 0) {
        int32_t n = arg_i(c, mem, 0);
        const uint32_t *ids = (const uint32_t *)arg_ptr(c, mem, 1);
        if (n > 0 && ids) {
            for (int32_t i = 0; i < n; i++) {
                uint32_t tid = ids[i];
                if (tid > 0 && tid < MAX_TRACKED_BUFS) {
                    g_tex_is_null_rt[tid] = 0;
                    g_tex_gw[tid] = g_tex_gh[tid] = 0;
                    g_tex_ifmt[tid] = g_tex_fmt[tid] = g_tex_type[tid] = 0;
                    g_tex_mip_filter[tid] = 0;
                    g_tex_aniso_val[tid] = 0;
                    rtt_track_remove(g_rtt_texs, tid);
                }
                for (int mi = 0; mi < MAX_FBO_META; mi++) {
                    if (g_fbo_meta[mi].id && g_fbo_meta[mi].tex == tid) {
                        fbo_meta_release(&g_fbo_meta[mi]);
                    }
                }
            }
        }
        p_glDeleteTextures(n, ids);
        return 1;
    }
    if (strcmp(fn, "glDepthFunc") == 0) { p_glDepthFunc(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDepthMask") == 0) { p_glDepthMask((uint8_t)arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDepthRangef") == 0) { p_glDepthRangef(arg_f(c, mem, 0), arg_f(c, mem, 1)); return 1; }
    if (strcmp(fn, "glDisable") == 0) { p_glDisable(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDisableVertexAttribArray") == 0) { p_glDisableVertexAttribArray(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glDiscardFramebufferEXT") == 0) { return 1; }
    if (strcmp(fn, "glDrawArrays") == 0) {
        if (g_gl_log && g_frame_count < 10)
            fprintf(stderr, "[GL] frame=%u DrawArrays(mode=0x%x, first=%d, cnt=%d) fbo=%u prog=%u\n",
                    g_frame_count, arg_u(c,mem,0), arg_i(c,mem,1), arg_i(c,mem,2), g_bound_fbo, g_cur_prog);
        pe_maybe_reflection_snapshot(g_cur_prog, g_bound_fbo);
        p_glDrawArrays(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_i(c, mem, 2));
        return 1;
    }
    if (strcmp(fn, "glDrawElements") == 0) {
        if (g_gl_log && g_frame_count < 10) {
            fprintf(stderr, "[GL] frame=%u DrawElements(mode=0x%x, cnt=%d, ibo=%u) fbo=%u prog=%u\n",
                    g_frame_count, arg_u(c,mem,0), arg_i(c,mem,1), g_bound_ibo, g_bound_fbo, g_cur_prog);
        }
        pe_maybe_reflection_snapshot(g_cur_prog, g_bound_fbo);
        p_glDrawElements(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_u(c, mem, 2), g_bound_ibo ? (const void *)(uintptr_t)arg_u(c, mem, 3) : arg_ptr(c, mem, 3));
        return 1;
    }
    if (strcmp(fn, "glEnable") == 0) { p_glEnable(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glEnableVertexAttribArray") == 0) { p_glEnableVertexAttribArray(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glFlush") == 0) { p_glFlush(); return 1; }
    if (strcmp(fn, "glFramebufferRenderbuffer") == 0 || strcmp(fn, "glFramebufferRenderbufferOES") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), att = arg_u(c, mem, 1), rbt = arg_u(c, mem, 2), rb = arg_u(c, mem, 3);
        if (att == GL_COLOR_ATTACHMENT0 && rb == g_screen_rbo) {
            g_screen_fbo = g_bound_fbo;
            p_glBindFramebuffer(tgt, virt_draw_fbo());
            return 1;
        }
        if (g_bound_fbo == g_screen_fbo && (att == GL_DEPTH_ATTACHMENT || att == GL_STENCIL_ATTACHMENT)) {
            g_depth_rbo = rb;
            return 1; /* virtual iPad FBO already has packed depth24+stencil8 */
        }
        if (g_bound_fbo != 0 && g_bound_fbo != g_screen_fbo) {
            FboMeta *fm = fbo_meta_find(g_bound_fbo, 1);
            if (fm) {
                if (att == GL_DEPTH_ATTACHMENT) fm->depth_rb = rb;
                else if (att == GL_STENCIL_ATTACHMENT) fm->stencil_rb = rb;
            }
            const RttTrack *rt = rtt_track_find(g_rtt_rbos, rb);
            if (rt) rtt_track_set(g_rtt_fbos, g_bound_fbo, rt->gw, rt->gh, rt->rw, rt->rh);
        }
        p_glFramebufferRenderbuffer(tgt, att, rbt, rb);
        return 1;
    }
    if (strcmp(fn, "glFramebufferTexture2D") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), att = arg_u(c, mem, 1), tt = arg_u(c, mem, 2), tex = arg_u(c, mem, 3);
        int32_t lvl = arg_i(c, mem, 4);
        if (g_bound_fbo != 0 && g_bound_fbo != g_screen_fbo && tt == GL_TEXTURE_2D && lvl == 0) {
            const RttTrack *rt = rtt_track_find(g_rtt_texs, tex);
            FboMeta *fm = fbo_meta_find(g_bound_fbo, 1);
            if (fm && att == GL_COLOR_ATTACHMENT0) {
                if (fm->active && fm->tex != tex) {
                    /* Guest recycled the FBO for a different color texture: drop old virtual RT */
                    uint32_t keep_id = g_bound_fbo;
                    fbo_meta_release(fm);
                    if (g_bound_fbo != keep_id) {
                        g_bound_fbo = keep_id;
                        if (p_glBindFramebuffer) p_glBindFramebuffer(tgt, keep_id);
                    }
                    fm = fbo_meta_find(keep_id, 1);
                }
                /* A guest texture id can be recycled/reused as the color target of
                 * a new FBO (e.g. Options/Career after a race). Drop any other
                 * virtualized RT that still claims this texture so BindTexture
                 * does not redirect it to the stale race snapshot. */
                for (int mi = 0; mi < MAX_FBO_META; mi++) {
                    FboMeta *om = &g_fbo_meta[mi];
                    if (om != fm && om->id && om->id != g_bound_fbo && om->tex == tex) {
                        fbo_meta_release(om);
                    }
                }
                fm->tex = tex;
            }
            if (rt) rtt_track_set(g_rtt_fbos, g_bound_fbo, rt->gw, rt->gh, rt->rw, rt->rh);
        }
        p_glFramebufferTexture2D(tgt, att, tt, tex, lvl);
        return 1;
    }
    if (strcmp(fn, "glFrontFace") == 0) { p_glFrontFace(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glGenBuffers") == 0) { p_glGenBuffers(arg_i(c, mem, 0), (uint32_t *)arg_mut(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGenFramebuffers") == 0 || strcmp(fn, "glGenFramebuffersOES") == 0) { p_glGenFramebuffers(arg_i(c, mem, 0), (uint32_t *)arg_mut(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGenRenderbuffers") == 0 || strcmp(fn, "glGenRenderbuffersOES") == 0) { p_glGenRenderbuffers(arg_i(c, mem, 0), (uint32_t *)arg_mut(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGenTextures") == 0) { p_glGenTextures(arg_i(c, mem, 0), (uint32_t *)arg_mut(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGenerateMipmap") == 0) { p_glGenerateMipmap(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glGetActiveAttrib") == 0) {
        p_glGetActiveAttrib(arg_u(c, mem, 0), arg_u(c, mem, 1), arg_i(c, mem, 2), (int32_t *)arg_mut(c, mem, 3), (int32_t *)arg_mut(c, mem, 4), (uint32_t *)arg_mut(c, mem, 5), (char *)arg_mut(c, mem, 6));
        return 1;
    }
    if (strcmp(fn, "glGetActiveUniform") == 0) {
        p_glGetActiveUniform(arg_u(c, mem, 0), arg_u(c, mem, 1), arg_i(c, mem, 2), (int32_t *)arg_mut(c, mem, 3), (int32_t *)arg_mut(c, mem, 4), (uint32_t *)arg_mut(c, mem, 5), (char *)arg_mut(c, mem, 6));
        return 1;
    }
    if (strcmp(fn, "glGetAttribLocation") == 0) { c->r0 = (uint32_t)p_glGetAttribLocation(arg_u(c, mem, 0), (const char *)arg_ptr(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGetError") == 0) { c->r0 = p_glGetError(); return 1; }
    if (strcmp(fn, "glGetFloatv") == 0) { p_glGetFloatv(arg_u(c, mem, 0), (float *)arg_mut(c, mem, 1)); return 1; }
    if (strcmp(fn, "glGetIntegerv") == 0) {
        uint32_t pname = arg_u(c, mem, 0);
        int32_t *out = (int32_t *)arg_mut(c, mem, 1);
        if (out && pname == GL_FRAMEBUFFER_BINDING) {
            *out = (int32_t)g_bound_fbo;
            return 1;
        }
        if (out && pname == GL_RENDERBUFFER_BINDING) {
            *out = (int32_t)g_bound_rbo;
            return 1;
        }
        if (out && pname == GL_VIEWPORT) {
            memcpy(out, g_guest_vp, sizeof(g_guest_vp));
            return 1;
        }
        if (out && pname == GL_SCISSOR_BOX && g_guest_sc_set) {
            memcpy(out, g_guest_sc, sizeof(g_guest_sc));
            return 1;
        }
        p_glGetIntegerv(pname, out);
        return 1;
    }
    if (strcmp(fn, "glGetProgramInfoLog") == 0) { p_glGetProgramInfoLog(arg_u(c, mem, 0), arg_i(c, mem, 1), (int32_t *)arg_mut(c, mem, 2), (char *)arg_mut(c, mem, 3)); return 1; }
    if (strcmp(fn, "glGetProgramiv") == 0) { p_glGetProgramiv(arg_u(c, mem, 0), arg_u(c, mem, 1), (int32_t *)arg_mut(c, mem, 2)); return 1; }
    if (strcmp(fn, "glGetRenderbufferParameterivOES") == 0 || strcmp(fn, "glGetRenderbufferParameteriv") == 0) {
        uint32_t pname = arg_u(c, mem, 1);
        int32_t *params = (int32_t *)arg_mut(c, mem, 2);
        if (g_bound_rbo == g_screen_rbo && params) {
            if (pname == GL_RENDERBUFFER_WIDTH) *params = g_guest_w;
            else if (pname == GL_RENDERBUFFER_HEIGHT) *params = g_guest_h;
            else *params = 0;
            return 1;
        }
        p_glGetRenderbufferParameteriv(arg_u(c, mem, 0), pname, params);
        return 1;
    }
    if (strcmp(fn, "glGetShaderInfoLog") == 0) { p_glGetShaderInfoLog(arg_u(c, mem, 0), arg_i(c, mem, 1), (int32_t *)arg_mut(c, mem, 2), (char *)arg_mut(c, mem, 3)); return 1; }
    if (strcmp(fn, "glGetShaderiv") == 0) { p_glGetShaderiv(arg_u(c, mem, 0), arg_u(c, mem, 1), (int32_t *)arg_mut(c, mem, 2)); return 1; }
    if (strcmp(fn, "glGetString") == 0) {
        uint32_t name = arg_u(c, mem, 0);
        if (name == GL_VENDOR) c->r0 = guest_str_cached(mem, &g_str_vendor, "Imagination Technologies");
        else if (name == GL_RENDERER) c->r0 = guest_str_cached(mem, &g_str_renderer, "PowerVR SGX 543");
        else if (name == GL_VERSION) c->r0 = guest_str_cached(mem, &g_str_version, "OpenGL ES 2.0 IMGSGX543");
        else if (name == GL_EXTENSIONS) c->r0 = guest_str_cached(mem, &g_str_exts, "GL_OES_mapbuffer GL_IMG_texture_compression_pvrtc GL_OES_rgb8_rgba8 GL_EXT_texture_format_BGRA8888 GL_APPLE_texture_format_BGRA8888 GL_IMG_texture_format_BGRA8888 GL_EXT_texture_filter_anisotropic GL_OES_texture_npot GL_OES_depth24 GL_OES_element_index_uint");
        else c->r0 = guest_str_cached(mem, &g_str_version, "OpenGL ES 2.0");
        return 1;
    }
    if (strcmp(fn, "glGetUniformLocation") == 0) {
        uint32_t pr = arg_u(c, mem, 0);
        const char *nm = (const char *)arg_ptr(c, mem, 1);
        int loc = p_glGetUniformLocation(pr, nm);
        c->r0 = (uint32_t)loc;
        if (nm && pr < 1024) {
            if (strcmp(nm, "MaskMatrix") == 0) g_prog_seen_mask[pr] = 1;
            else if (strcmp(nm, "DifMatrix") == 0) g_prog_seen_dif[pr] = 1;
            if (g_prog_seen_mask[pr] && g_prog_seen_dif[pr]) g_prog_mask2d[pr] = 1;
        }
        return 1;
    }
    if (strcmp(fn, "glLineWidth") == 0) { p_glLineWidth(arg_f(c, mem, 0)); return 1; }
    if (strcmp(fn, "glLinkProgram") == 0) {
        uint32_t pr = arg_u(c, mem, 0);
        p_glLinkProgram(pr);
        int32_t ok = 0; p_glGetProgramiv(pr, 0x8B82 /* GL_LINK_STATUS */, &ok);
        if (!ok || g_gl_log) {
            char logbuf[512] = {0}; int32_t ll = 0;
            p_glGetProgramInfoLog(pr, sizeof(logbuf), &ll, logbuf);
            if (!ok || g_gl_log >= 2) fprintf(stderr, "[GL] LinkProgram(%u) ok=%d log=%s\n", pr, ok, logbuf);
        }

        return 1;
    }
    if (strcmp(fn, "glMapBufferOES") == 0) {
        uint32_t tgt = arg_u(c, mem, 0);
        uint32_t bid = (tgt == GL_ARRAY_BUFFER) ? g_bound_vbo : g_bound_ibo;
        uint32_t sz = (bid < MAX_TRACKED_BUFS && g_buf_sizes[bid]) ? g_buf_sizes[bid] : 65536u;
        uint32_t va = guest_malloc(mem, sz);
        if (tgt == GL_ARRAY_BUFFER) { g_mapped_vbo_va = va; g_mapped_vbo_sz = sz; }
        else { g_mapped_ibo_va = va; g_mapped_ibo_sz = sz; }
        c->r0 = va;
        return 1;
    }
    if (strcmp(fn, "glPixelStorei") == 0) {
        uint32_t pname = arg_u(c, mem, 0);
        int32_t param = arg_i(c, mem, 1);
        if (pname == GL_UNPACK_ALIGNMENT && (param == 1 || param == 2 || param == 4 || param == 8)) {
            g_unpack_alignment = param;
        }
        p_glPixelStorei(pname, param);
        return 1;
    }
    if (strcmp(fn, "glPolygonOffset") == 0) { p_glPolygonOffset(arg_f(c, mem, 0), arg_f(c, mem, 1)); return 1; }
    if (strcmp(fn, "glReadPixels") == 0) {
        int on_screen = (g_virt_msaa_fbo && (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo));
        if (on_screen) {
            uint8_t en_sc = p_glIsEnabled ? p_glIsEnabled(GL_SCISSOR_TEST) : 0;
            if (en_sc) p_glDisable(GL_SCISSOR_TEST);
            resolve_virt_msaa_if_needed();
            if (en_sc) p_glEnable(GL_SCISSOR_TEST);
            p_glBindFramebuffer(GL_FRAMEBUFFER, g_virt_fbo);
        }
        p_glReadPixels(arg_i(c, mem, 0), arg_i(c, mem, 1), arg_i(c, mem, 2), arg_i(c, mem, 3), arg_u(c, mem, 4), arg_u(c, mem, 5), arg_mut(c, mem, 6));
        if (on_screen) p_glBindFramebuffer(GL_FRAMEBUFFER, virt_draw_fbo());
        return 1;
    }
    if (strcmp(fn, "glRenderbufferStorage") == 0 || strcmp(fn, "glRenderbufferStorageOES") == 0) {
        if (g_bound_rbo == g_screen_rbo || g_bound_rbo == g_depth_rbo) return 1;
        int32_t gw = arg_i(c, mem, 2), gh = arg_i(c, mem, 3);
        int32_t rw = gw, rh = gh;
        if (rtt_scaled_size(gw, gh, &rw, &rh)) {
            rtt_track_set(g_rtt_rbos, g_bound_rbo, gw, gh, rw, rh);
        } else {
            rtt_track_set(g_rtt_rbos, g_bound_rbo, 0, 0, 0, 0);
        }
        p_glRenderbufferStorage(arg_u(c, mem, 0), arg_u(c, mem, 1), rw, rh);
        return 1;
    }
    if (strcmp(fn, "glRenderbufferStorageMultisampleAPPLE") == 0 || strcmp(fn, "glResolveMultisampleFramebufferAPPLE") == 0) { return 1; }
    if (strcmp(fn, "glSampleCoverage") == 0) { p_glSampleCoverage(arg_f(c, mem, 0), (uint8_t)arg_u(c, mem, 1)); return 1; }
    if (strcmp(fn, "glScissor") == 0) {
        int32_t x = arg_i(c, mem, 0), y = arg_i(c, mem, 1), w = arg_i(c, mem, 2), h = arg_i(c, mem, 3);
        g_guest_sc[0] = x; g_guest_sc[1] = y; g_guest_sc[2] = w; g_guest_sc[3] = h;
        g_guest_sc_set = 1;
        if (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo) {
            int32_t sx, sy, sw, sh;
            scale_guest_to_rb(x, y, w, h, &sx, &sy, &sw, &sh);
            p_glScissor(sx, sy, sw, sh);
        } else {
            FboMeta *sf = fbo_meta_find(g_bound_fbo, 0);
            const RttTrack *rt = (sf && sf->active) ? NULL : rtt_track_find(g_rtt_fbos, g_bound_fbo);
            if (sf && sf->active) {
                int32_t sx, sy, sw, sh;
                special_fbo_transform(sf, x, y, w, h, &sx, &sy, &sw, &sh);
                p_glScissor(sx, sy, sw, sh);
            } else if (rt) {
                int32_t sx, sy, sw, sh;
                scale_rtt_rect(rt, x, y, w, h, &sx, &sy, &sw, &sh);
                p_glScissor(sx, sy, sw, sh);
            } else {
                p_glScissor(x, y, w, h);
            }
        }
        return 1;
    }
    if (strcmp(fn, "glShaderSource") == 0) {
        uint32_t shader = arg_u(c, mem, 0);
        int32_t count = arg_i(c, mem, 1);
        const uint32_t *gstrs = (const uint32_t *)arg_ptr(c, mem, 2);
        const int32_t *lens = (const int32_t *)arg_ptr(c, mem, 3);
        const char *highp_hdr = "#define GLITCH_USE_HIGHP\n";
        size_t hdr_len = strlen(highp_hdr);
        size_t tot = hdr_len + 32;
        const char **ptrs = (const char **)alloca((size_t)(count > 0 ? count : 1) * sizeof(const char *));
        for (int i = 0; i < count; i++) {
            ptrs[i] = gstrs[i] ? (const char *)(mem + gstrs[i]) : "";
            int l = (lens && lens[i] >= 0) ? lens[i] : (int)strlen(ptrs[i]);
            if (l > 0) tot += (size_t)l;
        }
        char *buf = (char *)malloc(tot);
        if (buf) {
            size_t p = 0;
            int need_highp = (video_get_quality() >= VID_QUAL_HIGH);
            if (need_highp) {
                memcpy(buf, highp_hdr, hdr_len);
                p = hdr_len;
            }
            for (int i = 0; i < count; i++) {
                int l = (lens && lens[i] >= 0) ? lens[i] : (int)strlen(ptrs[i]);
                if (l > 0) { memcpy(buf + p, ptrs[i], (size_t)l); p += (size_t)l; }
            }
            buf[p] = '\0';
            if (shader < 4096u && (strstr(buf, "vCoord2") || strstr(buf, "FrameBuffer"))) {
                g_shader_ref[shader] = 1;
            }
            if (need_highp && (!strstr(buf + hdr_len, "GLITCH_USE_HIGHP") ||
                               strstr(buf + hdr_len, "#define GLITCH_USE_HIGHP"))) {
                memmove(buf, buf + hdr_len, p - hdr_len + 1);
                p -= hdr_len;
            }
            /* Sanitize Apple PowerVR permissive preprocessor typo "#endif]" in shipped Glitch/UnlitTexturedFP.glsl */
            char *hit = buf;
            while ((hit = strstr(hit, "#endif]")) != NULL) {
                hit[6] = ' ';
            }
            /* Car-body screen-space reflection shader maps reflection vectors into the
             * engine's old 960x640 subrect of the 1024x1024 RT. Our reflection snapshot
             * texture is full logical screen, so remap vCoord2 to the full [0,1] UV square. */
            {
                static const char *r_from[2] = { "vec2(0.46875, 0.3125)", "vec2(0.46875, -0.3125)" };
                static const char *r_to[2]   = { "vec2(0.5, 0.5)", "vec2(0.5, -0.5)" };
                for (int ri = 0; ri < 2; ri++) {
                    char *m = strstr(buf, r_from[ri]);
                    if (m) {
                        size_t ol = strlen(r_from[ri]), nl = strlen(r_to[ri]);
                        memmove(m + nl, m + ol, strlen(m + ol) + 1);
                        memcpy(m, r_to[ri], nl);
                    }
                }
            }
            /* Sharpen 3D mipmap selection at ULTRA quality when SSAA + 16x AF are active */
            if (video_get_quality() >= VID_QUAL_ULTRA) {
                const char *old_mac = "#define TEXTURE2D(sampler, coord, bias) texture2D(sampler, coord, bias)";
                const char *new_mac = "#define TEXTURE2D(sampler, coord, bias) texture2D(sampler, coord, (bias)-0.5)";
                char *m = strstr(buf, old_mac);
                if (m) {
                    size_t ol = strlen(old_mac), nl = strlen(new_mac);
                    if (nl > ol) {
                        memmove(m + nl, m + ol, strlen(m + ol) + 1);
                    }
                    memcpy(m, new_mac, nl);
                }
            }
            if (shader < 512) {
                free(g_last_shader_src[shader]);
                g_last_shader_src[shader] = buf;
            }
            const char *one = buf;
            p_glShaderSource(shader, 1, &one, NULL);
            if (shader >= 512) free(buf);
        } else {
            p_glShaderSource(shader, count, ptrs, lens);
        }
        return 1;
    }
    if (strcmp(fn, "glStencilFunc") == 0) { p_glStencilFunc(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_u(c, mem, 2)); return 1; }
    if (strcmp(fn, "glStencilMask") == 0) { p_glStencilMask(arg_u(c, mem, 0)); return 1; }
    if (strcmp(fn, "glStencilOp") == 0) { p_glStencilOp(arg_u(c, mem, 0), arg_u(c, mem, 1), arg_u(c, mem, 2)); return 1; }
    if (strcmp(fn, "glTexImage2D") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), fmt = arg_u(c, mem, 6), type = arg_u(c, mem, 7);
        int32_t lvl = arg_i(c, mem, 1), ifmt = arg_i(c, mem, 2), w = arg_i(c, mem, 3), h = arg_i(c, mem, 4), brd = arg_i(c, mem, 5);
        const void *px = arg_ptr(c, mem, 8);
        if (tgt == GL_TEXTURE_2D && lvl == 0 && px != NULL) {
            uint32_t guest_tid = g_bound_tex_units[g_active_tex_unit & 15u];
            if (guest_tid) {
                for (int i = 0; i < MAX_FBO_META; i++) {
                    if (g_fbo_meta[i].active && g_fbo_meta[i].tex == guest_tid) {
                        /* Uploading pixel data means this id is now a regular texture,
                         * not the hidden virtual RT: bind the real guest texture first. */
                        p_glBindTexture(tgt, guest_tid);
                        fbo_meta_deactivate(&g_fbo_meta[i]);
                        break;
                    }
                }
            }
        }
        int32_t cur_tex = 0; p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &cur_tex);
        if (lvl == 0 && tgt == GL_TEXTURE_2D && cur_tex > 0 && cur_tex < MAX_TRACKED_BUFS) {
            if (px == NULL) {
                g_tex_gw[cur_tex] = w;
                g_tex_gh[cur_tex] = h;
                g_tex_ifmt[cur_tex] = ifmt;
                g_tex_fmt[cur_tex] = (int32_t)fmt;
                g_tex_type[cur_tex] = (int32_t)type;
                g_tex_is_null_rt[cur_tex] = 1;
            } else {
                g_tex_is_null_rt[cur_tex] = 0;
            }
        }
        uint8_t *converted = convert_bgra_pixels(px, w, h, &ifmt, &fmt, type);
        const void *upload_px = converted ? (const void *)converted : px;
        int32_t up_w = w, up_h = h;
        if (px == NULL && lvl == 0 && tgt == GL_TEXTURE_2D && cur_tex > 0) {
            int32_t rw = w, rh = h;
            if (rtt_scaled_size(w, h, &rw, &rh)) {
                up_w = rw; up_h = rh;
                rtt_track_set(g_rtt_texs, (uint32_t)cur_tex, w, h, rw, rh);
            } else {
                rtt_track_set(g_rtt_texs, (uint32_t)cur_tex, 0, 0, 0, 0);
            }
        } else if (lvl == 0 && tgt == GL_TEXTURE_2D && cur_tex > 0) {
            rtt_track_set(g_rtt_texs, (uint32_t)cur_tex, 0, 0, 0, 0);
        }
        if (fmt == 0x1908 && type == 0x1401 && upload_px) dump_tex_ppm(cur_tex, lvl, w, h, (const uint8_t *)upload_px);
        p_glTexImage2D(tgt, lvl, ifmt, up_w, up_h, brd, fmt, type, upload_px);
        free(converted);
        uint32_t err = p_glGetError ? p_glGetError() : 0;
        if (g_gl_log >= 2 || err) {
            fprintf(stderr, "[GL_TEX] tid=%lu tex=%d tgt=0x%x lvl=%d ifmt=0x%x fmt=0x%x type=0x%x %dx%d (up=%dx%d) ptr=%p err=0x%x\n",
                    (unsigned long)GetCurrentThreadId(), cur_tex, tgt, lvl, ifmt, fmt, type, w, h, up_w, up_h, px, err);
        }
        return 1;
    }
    if (strcmp(fn, "glTexParameterf") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), pname = arg_u(c, mem, 1);
        float param = arg_f(c, mem, 2);
        if (tgt == GL_TEXTURE_2D && pname == GL_TEXTURE_MIN_FILTER && video_get_quality() >= VID_QUAL_HIGH) {
            int32_t ip = (int32_t)param;
            if (ip == 0x2700 || ip == 0x2701 || ip == 0x2702) param = (float)0x2703;
        }
        p_glTexParameterf(tgt, pname, param);
        maybe_apply_anisotropy(tgt, pname, (int32_t)param);
        return 1;
    }
    if (strcmp(fn, "glTexParameteri") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), pname = arg_u(c, mem, 1);
        int32_t param = arg_i(c, mem, 2);
        if (tgt == GL_TEXTURE_2D && pname == GL_TEXTURE_MIN_FILTER && video_get_quality() >= VID_QUAL_HIGH) {
            if (param == 0x2700 || param == 0x2701 || param == 0x2702) param = 0x2703; /* GL_LINEAR_MIPMAP_LINEAR */
        }
        p_glTexParameteri(tgt, pname, param);
        maybe_apply_anisotropy(tgt, pname, param);
        return 1;
    }
    if (strcmp(fn, "glTexSubImage2D") == 0) {
        uint32_t tgt = arg_u(c, mem, 0), fmt = arg_u(c, mem, 6), type = arg_u(c, mem, 7);
        int32_t lvl = arg_i(c, mem, 1), xoff = arg_i(c, mem, 2), yoff = arg_i(c, mem, 3);
        int32_t w = arg_i(c, mem, 4), h = arg_i(c, mem, 5);
        int32_t dummy_ifmt = (int32_t)fmt;
        const void *px = arg_ptr(c, mem, 8);
        uint8_t *converted = convert_bgra_pixels(px, w, h, &dummy_ifmt, &fmt, type);
        const void *upload_px = converted ? (const void *)converted : px;
        p_glTexSubImage2D(tgt, lvl, xoff, yoff, w, h, fmt, type, upload_px);
        free(converted);
        if (g_gl_log >= 2) {
            uint32_t err = p_glGetError ? p_glGetError() : 0;
            fprintf(stderr, "[GL_SUBTEX] tgt=0x%x lvl=%d off=(%d,%d) %dx%d fmt=0x%x type=0x%x err=0x%x\n",
                    tgt, lvl, xoff, yoff, w, h, fmt, type, err);
        }
        return 1;
    }
    if (strcmp(fn, "glUniform1f") == 0) { p_glUniform1f(arg_i(c, mem, 0), arg_f(c, mem, 1)); return 1; }
    if (strcmp(fn, "glUniform1fv") == 0) { p_glUniform1fv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const float *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform1i") == 0) { p_glUniform1i(arg_i(c, mem, 0), arg_i(c, mem, 1)); return 1; }
    if (strcmp(fn, "glUniform1iv") == 0) { p_glUniform1iv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const int32_t *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform2fv") == 0) { p_glUniform2fv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const float *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform2iv") == 0) { p_glUniform2iv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const int32_t *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform3fv") == 0) { p_glUniform3fv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const float *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform3iv") == 0) { p_glUniform3iv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const int32_t *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform4fv") == 0) { p_glUniform4fv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const float *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniform4iv") == 0) { p_glUniform4iv(arg_i(c, mem, 0), arg_i(c, mem, 1), (const int32_t *)arg_ptr(c, mem, 2)); return 1; }
    if (strcmp(fn, "glUniformMatrix4fv") == 0) {
        const float *mv = (const float *)arg_ptr(c, mem, 3);
        float tmpm[16];
        /* 2D overlay projection inside the clipped PostEffects RT uses the clipped
         * 1024-wide viewport instead of the 1366 logical canvas, stretching the
         * minimap horizontally on RT frames. Re-scale its ortho x-axis around the
         * left edge so RT and direct frames match. */
        if (mv && g_cur_prog < 1024 && g_prog_mask2d[g_cur_prog] && arg_i(c, mem, 0) == 0) {
            FboMeta *sf = fbo_meta_find(g_bound_fbo, 0);
            if (sf && sf->active && sf->logicalW > sf->gw && sf->gw > 0) {
                int32_t oldW = (g_guest_vp[2] > 0 && g_guest_vp[2] < sf->logicalW) ? g_guest_vp[2] : sf->gw;
                float a = (float)oldW / (float)sf->logicalW;
                if (a > 0.0f && a < 1.0f && fabsf(mv[0]) > fabsf(mv[1])) {
                    memcpy(tmpm, mv, sizeof(tmpm));
                    tmpm[0] = mv[0] * a;
                    tmpm[4] = mv[4] * a;
                    tmpm[8] = mv[8] * a;
                    tmpm[12] = a * (mv[12] + 1.0f) - 1.0f;
                    mv = tmpm;
                }
            }
        }
        p_glUniformMatrix4fv(arg_i(c, mem, 0), arg_i(c, mem, 1), (uint8_t)arg_u(c, mem, 2), mv);
        return 1;
    }
    if (strcmp(fn, "glUnmapBufferOES") == 0) {
        uint32_t tgt = arg_u(c, mem, 0);
        if (tgt == GL_ARRAY_BUFFER && g_mapped_vbo_va) {
            p_glBufferSubData(tgt, 0, (intptr_t)g_mapped_vbo_sz, mem + g_mapped_vbo_va);
            guest_free(mem, g_mapped_vbo_va);
            g_mapped_vbo_va = 0;
        } else if (tgt == GL_ELEMENT_ARRAY_BUFFER && g_mapped_ibo_va) {
            p_glBufferSubData(tgt, 0, (intptr_t)g_mapped_ibo_sz, mem + g_mapped_ibo_va);
            guest_free(mem, g_mapped_ibo_va);
            g_mapped_ibo_va = 0;
        }
        c->r0 = 1u;
        return 1;
    }
    if (strcmp(fn, "glUseProgram") == 0) { g_cur_prog = arg_u(c, mem, 0); p_glUseProgram(g_cur_prog); return 1; }
    if (strcmp(fn, "glVertexAttrib4f") == 0) { p_glVertexAttrib4f(arg_u(c, mem, 0), arg_f(c, mem, 1), arg_f(c, mem, 2), arg_f(c, mem, 3), arg_f(c, mem, 4)); return 1; }
    if (strcmp(fn, "glVertexAttribPointer") == 0) {
        uint32_t ptr_arg = arg_u(c, mem, 5);
        const void *p = g_bound_vbo ? (const void *)(uintptr_t)ptr_arg : (ptr_arg ? (const void *)(mem + ptr_arg) : NULL);
        p_glVertexAttribPointer(arg_u(c, mem, 0), arg_i(c, mem, 1), arg_u(c, mem, 2), (uint8_t)arg_u(c, mem, 3), arg_i(c, mem, 4), p);
        return 1;
    }
    if (strcmp(fn, "glViewport") == 0) {
        int32_t x = arg_i(c, mem, 0), y = arg_i(c, mem, 1), w = arg_i(c, mem, 2), h = arg_i(c, mem, 3);
        if (g_gl_log && g_frame_count < 10) fprintf(stderr, "[GL] Viewport(%d,%d,%d,%d) fbo=%u\n", x, y, w, h, g_bound_fbo);
        g_guest_vp_set = 1;
        g_guest_vp[0] = x; g_guest_vp[1] = y; g_guest_vp[2] = w; g_guest_vp[3] = h;
        if (g_bound_fbo == 0 || g_bound_fbo == g_screen_fbo) {
            if (g_fbo_dirty) ensure_virt_fbo_size();
            int32_t sx, sy, sw, sh;
            scale_guest_to_rb(x, y, w, h, &sx, &sy, &sw, &sh);
            p_glViewport(sx, sy, sw, sh);
        } else {
            FboMeta *sf = fbo_meta_find(g_bound_fbo, 0);
            const RttTrack *rt = (sf && sf->active) ? NULL : rtt_track_find(g_rtt_fbos, g_bound_fbo);
            if (sf && sf->active) {
                int32_t sx, sy, sw, sh;
                special_fbo_transform(sf, x, y, w, h, &sx, &sy, &sw, &sh);
                p_glViewport(sx, sy, sw, sh);
            } else if (rt) {
                int32_t sx, sy, sw, sh;
                scale_rtt_rect(rt, x, y, w, h, &sx, &sy, &sw, &sh);
                p_glViewport(sx, sy, sw, sh);
            } else {
                p_glViewport(x, y, w, h);
            }
        }
        return 1;
    }
    return 0;
}
