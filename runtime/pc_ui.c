/*
 * Clean in-window GLES2 Video & Display overlay for Fast Five HD (iOS recomp).
 * Toggle anytime with F3 (mouse + keyboard interactive), F11 / Alt+Enter for fullscreen.
 */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime/gl_win32.h"
#include "runtime/pc_ui.h"
#include "runtime/resolution.h"
#include "runtime/video.h"
#include "runtime/controls.h"
#include "runtime/overrides.h"

typedef unsigned int GLenum;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLuint;
typedef unsigned char GLboolean;
typedef char GLchar;

#define GL_TRUE                  1
#define GL_FALSE                 0
#define GL_TRIANGLES             0x0004
#define GL_UNSIGNED_BYTE         0x1401
#define GL_FLOAT                 0x1406
#define GL_RGBA                  0x1908
#define GL_BLEND                 0x0BE2
#define GL_SRC_ALPHA             0x0302
#define GL_ONE_MINUS_SRC_ALPHA   0x0303
#define GL_CULL_FACE             0x0B44
#define GL_DEPTH_TEST            0x0B71
#define GL_SCISSOR_TEST          0x0C11
#define GL_STENCIL_TEST          0x0B90
#define GL_TEXTURE_2D            0x0DE1
#define GL_TEXTURE0              0x84C0
#define GL_TEXTURE_MAG_FILTER    0x2800
#define GL_TEXTURE_MIN_FILTER    0x2801
#define GL_TEXTURE_WRAP_S        0x2802
#define GL_TEXTURE_WRAP_T        0x2803
#define GL_NEAREST               0x2600
#define GL_CLAMP_TO_EDGE         0x812F
#define GL_UNPACK_ALIGNMENT      0x0CF5
#define GL_ARRAY_BUFFER          0x8892
#define GL_ELEMENT_ARRAY_BUFFER  0x8893
#define GL_VERTEX_SHADER         0x8B31
#define GL_FRAGMENT_SHADER       0x8B30
#define GL_LINK_STATUS           0x8B82
#define GL_COMPILE_STATUS        0x8B81
#define GL_CURRENT_PROGRAM       0x8B8D
#define GL_FRAMEBUFFER           0x8D40
#define GL_FRAMEBUFFER_BINDING   0x8CA6
#define GL_ARRAY_BUFFER_BINDING  0x8894
#define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#define GL_TEXTURE_BINDING_2D    0x8069
#define GL_ACTIVE_TEXTURE        0x84E0
#define GL_VIEWPORT              0x0BA2
#define GL_COLOR_WRITEMASK       0x0C23
#define GL_BLEND_SRC_RGB         0x80C9
#define GL_BLEND_DST_RGB         0x80C8
#define GL_BLEND_SRC_ALPHA       0x80CB
#define GL_BLEND_DST_ALPHA       0x80CA
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED        0x8622
#define GL_VERTEX_ATTRIB_ARRAY_SIZE           0x8623
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE         0x8624
#define GL_VERTEX_ATTRIB_ARRAY_TYPE           0x8625
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED     0x886A
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING 0x889F
#define GL_VERTEX_ATTRIB_ARRAY_POINTER        0x8645

/* 5x7 ASCII font bitmap (printable ASCII 32..95) */
static const uint8_t k_font5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
};

#define MAX_UI_VERTS 16384
#define ATLAS_W      512
#define ATLAS_H      16

typedef struct { float x, y, u, v, r, g, b, a; } UiVert;
static UiVert g_verts[MAX_UI_VERTS];
static int    g_vcount = 0;

static GLuint g_prog = 0;
static GLint  g_u_tex = -1;
static GLuint g_atlas_tex = 0;
static int    g_gl_ready = 0;

static void (__stdcall *q_glUseProgram)(GLuint);
static void (__stdcall *q_glBindFramebuffer)(GLenum, GLuint);
static void (__stdcall *q_glViewport)(GLint, GLint, GLsizei, GLsizei);
static void (__stdcall *q_glDisable)(GLenum);
static void (__stdcall *q_glEnable)(GLenum);
static void (__stdcall *q_glBlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum);
static void (__stdcall *q_glBlendFunc)(GLenum, GLenum);
static void (__stdcall *q_glColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);
static void (__stdcall *q_glActiveTexture)(GLenum);
static void (__stdcall *q_glBindTexture)(GLenum, GLuint);
static void (__stdcall *q_glUniform1i)(GLint, GLint);
static void (__stdcall *q_glBindBuffer)(GLenum, GLuint);
static void (__stdcall *q_glEnableVertexAttribArray)(GLuint);
static void (__stdcall *q_glDisableVertexAttribArray)(GLuint);
static void (__stdcall *q_glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
static void (__stdcall *q_glDrawArrays)(GLenum, GLint, GLsizei);
static void (__stdcall *q_glGetIntegerv)(GLenum, GLint *);
static GLboolean (__stdcall *q_glIsEnabled)(GLenum);
static void (__stdcall *q_glGetVertexAttribiv)(GLuint, GLenum, GLint *);
static void (__stdcall *q_glGetVertexAttribPointerv)(GLuint, GLenum, void **);
static GLuint (__stdcall *q_glCreateShader)(GLenum);
static void (__stdcall *q_glShaderSource)(GLuint, GLsizei, const GLchar *const*, const GLint *);
static void (__stdcall *q_glCompileShader)(GLuint);
static void (__stdcall *q_glGetShaderiv)(GLuint, GLenum, GLint *);
static GLuint (__stdcall *q_glCreateProgram)(void);
static void (__stdcall *q_glAttachShader)(GLuint, GLuint);
static void (__stdcall *q_glBindAttribLocation)(GLuint, GLuint, const GLchar *);
static void (__stdcall *q_glLinkProgram)(GLuint);
static void (__stdcall *q_glGetProgramiv)(GLuint, GLenum, GLint *);
static GLint (__stdcall *q_glGetUniformLocation)(GLuint, const GLchar *);
static void (__stdcall *q_glDeleteShader)(GLuint);
static void (__stdcall *q_glGenTextures)(GLsizei, GLuint *);
static void (__stdcall *q_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (__stdcall *q_glTexParameteri)(GLenum, GLenum, GLint);
static void (__stdcall *q_glPixelStorei)(GLenum, GLint);

static int load_gl(void) {
    if (g_gl_ready > 0) return 1;
    if (g_gl_ready < 0) return 0;

#define QLOAD(x) q_##x = (void *)gl_win32_get_gles_proc(#x); if (!q_##x) { g_gl_ready = -1; return 0; }
    QLOAD(glUseProgram); QLOAD(glBindFramebuffer); QLOAD(glViewport);
    QLOAD(glDisable); QLOAD(glEnable); QLOAD(glBlendFuncSeparate); QLOAD(glBlendFunc);
    QLOAD(glColorMask); QLOAD(glActiveTexture); QLOAD(glBindTexture); QLOAD(glUniform1i);
    QLOAD(glBindBuffer); QLOAD(glEnableVertexAttribArray); QLOAD(glDisableVertexAttribArray);
    QLOAD(glVertexAttribPointer); QLOAD(glDrawArrays); QLOAD(glGetIntegerv);
    QLOAD(glIsEnabled); QLOAD(glGetVertexAttribiv); QLOAD(glGetVertexAttribPointerv);
    QLOAD(glCreateShader); QLOAD(glShaderSource); QLOAD(glCompileShader); QLOAD(glGetShaderiv);
    QLOAD(glCreateProgram); QLOAD(glAttachShader); QLOAD(glBindAttribLocation);
    QLOAD(glLinkProgram); QLOAD(glGetProgramiv); QLOAD(glGetUniformLocation);
    QLOAD(glDeleteShader); QLOAD(glGenTextures); QLOAD(glTexImage2D);
    QLOAD(glTexParameteri); QLOAD(glPixelStorei);
#undef QLOAD

    static const char *k_vs =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "attribute vec4 a_col;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_col;\n"
        "void main() { v_uv = a_uv; v_col = a_col; gl_Position = vec4(a_pos, 0.0, 1.0); }\n";
    static const char *k_fs =
        "precision mediump float;\n"
        "uniform sampler2D u_tex;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_col;\n"
        "void main() { gl_FragColor = v_col * texture2D(u_tex, v_uv); }\n";

    GLuint vs = q_glCreateShader(GL_VERTEX_SHADER);
    GLuint fs = q_glCreateShader(GL_FRAGMENT_SHADER);
    q_glShaderSource(vs, 1, &k_vs, NULL);
    q_glShaderSource(fs, 1, &k_fs, NULL);
    q_glCompileShader(vs);
    q_glCompileShader(fs);
    GLint okv = 0, okf = 0;
    q_glGetShaderiv(vs, GL_COMPILE_STATUS, &okv);
    q_glGetShaderiv(fs, GL_COMPILE_STATUS, &okf);
    if (!okv || !okf) {
        q_glDeleteShader(vs);
        q_glDeleteShader(fs);
        g_gl_ready = -1;
        return 0;
    }

    g_prog = q_glCreateProgram();
    q_glAttachShader(g_prog, vs);
    q_glAttachShader(g_prog, fs);
    q_glBindAttribLocation(g_prog, 0u, "a_pos");
    q_glBindAttribLocation(g_prog, 1u, "a_uv");
    q_glBindAttribLocation(g_prog, 2u, "a_col");
    q_glLinkProgram(g_prog);
    q_glDeleteShader(vs);
    q_glDeleteShader(fs);
    GLint okl = 0;
    q_glGetProgramiv(g_prog, GL_LINK_STATUS, &okl);
    if (!okl) {
        g_gl_ready = -1;
        return 0;
    }
    g_u_tex = q_glGetUniformLocation(g_prog, "u_tex");

    static uint8_t atlas[ATLAS_H][ATLAS_W][4];
    memset(atlas, 0, sizeof(atlas));
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 5; x++) {
            atlas[y][x][0] = 255; atlas[y][x][1] = 255;
            atlas[y][x][2] = 255; atlas[y][x][3] = 255;
        }
    }
    for (int gi = 0; gi < 64; gi++) {
        int gx = (gi + 1) * 6;
        for (int col = 0; col < 5; col++) {
            uint8_t bits = k_font5x7[gi][col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1u << row)) {
                    atlas[1 + row][gx + col][0] = 255;
                    atlas[1 + row][gx + col][1] = 255;
                    atlas[1 + row][gx + col][2] = 255;
                    atlas[1 + row][gx + col][3] = 255;
                }
            }
        }
    }

    GLint prev_tex = 0, prev_align = 4;
    q_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    q_glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
    q_glGenTextures(1, &g_atlas_tex);
    q_glBindTexture(GL_TEXTURE_2D, g_atlas_tex);
    q_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    q_glTexImage2D(GL_TEXTURE_2D, 0, (GLint)GL_RGBA, ATLAS_W, ATLAS_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas);
    q_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)GL_NEAREST);
    q_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)GL_NEAREST);
    q_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)GL_CLAMP_TO_EDGE);
    q_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)GL_CLAMP_TO_EDGE);
    q_glPixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
    q_glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex);

    g_gl_ready = 1;
    return 1;
}

/* Coordinate mode: 0 = legacy 1024x768 overlay design frame (F3 panel),
 * 1 = native in-game landscape canvas (e.g. 1366x768 at 16:9, 1024x768 at 4:3)
 * so in-game UI aligns pixel-exactly with the game's own Flash layout. */
static int g_coord_mode = 0;

/* Map coords -> window NDC [-1, 1] inside active viewport */
static void to_ndc(float dx, float dy, float *nx, float *ny) {
    double wx = 0.0, wy = 0.0;
    if (g_coord_mode == 1) {
        int gw = 768, gh = 1366;
        gl_win32_get_size(&gw, &gh);
        if (gw <= 0 || gh <= 0) { gw = 768; gh = 1366; }
        double lw = (double)gh, lh = (double)gw;
        wx = (double)g_resolution.vp_x + ((double)dx / lw) * (double)g_resolution.vp_w;
        wy = (double)g_resolution.vp_y_top + ((double)dy / lh) * (double)g_resolution.vp_h;
    } else {
        asphalt6_design_to_win((double)dx, (double)dy, &wx, &wy);
    }
    int ww = res_win_width();
    int wh = res_win_height();
    if (ww <= 0) ww = 1280;
    if (wh <= 0) wh = 720;
    *nx = (float)(2.0 * wx / (double)ww - 1.0);
    *ny = (float)(1.0 - 2.0 * wy / (double)wh);
}

/* Window client pixels -> native in-game landscape canvas coordinates */
static void win_to_logical(float host_x, float host_y, float *lx, float *ly) {
    int gw = 768, gh = 1366;
    gl_win32_get_size(&gw, &gh);
    if (gw <= 0 || gh <= 0) { gw = 768; gh = 1366; }
    double lw = (double)gh, lh = (double)gw;
    double vp_w = (double)(g_resolution.vp_w > 0 ? g_resolution.vp_w : 1);
    double vp_h = (double)(g_resolution.vp_h > 0 ? g_resolution.vp_h : 1);
    double u = ((double)host_x - (double)g_resolution.vp_x) / vp_w;
    double v = ((double)host_y - (double)g_resolution.vp_y_top) / vp_h;
    if (lx) *lx = (float)(u * lw);
    if (ly) *ly = (float)(v * lh);
}

static void push_quad(float x0, float y0, float x1, float y1,
                      float u0, float v0, float u1, float v1,
                      uint32_t rgba) {
    if (g_vcount + 6 > MAX_UI_VERTS) return;
    float r = (float)((rgba >> 24) & 0xFFu) / 255.0f;
    float g = (float)((rgba >> 16) & 0xFFu) / 255.0f;
    float b = (float)((rgba >> 8)  & 0xFFu) / 255.0f;
    float a = (float)(rgba & 0xFFu) / 255.0f;
    float nx0, ny0, nx1, ny1;
    to_ndc(x0, y0, &nx0, &ny0);
    to_ndc(x1, y1, &nx1, &ny1);

    UiVert *v = &g_verts[g_vcount];
    v[0] = (UiVert){ nx0, ny0, u0, v0, r, g, b, a };
    v[1] = (UiVert){ nx1, ny0, u1, v0, r, g, b, a };
    v[2] = (UiVert){ nx1, ny1, u1, v1, r, g, b, a };
    v[3] = (UiVert){ nx0, ny0, u0, v0, r, g, b, a };
    v[4] = (UiVert){ nx1, ny1, u1, v1, r, g, b, a };
    v[5] = (UiVert){ nx0, ny1, u0, v1, r, g, b, a };
    g_vcount += 6;
}

static void draw_rect(float x, float y, float w, float h, uint32_t rgba) {
    float u = 2.5f / (float)ATLAS_W;
    float v = 2.5f / (float)ATLAS_H;
    push_quad(x, y, x + w, y + h, u, v, u, v, rgba);
}

static void draw_border(float x, float y, float w, float h, float t, uint32_t rgba) {
    draw_rect(x, y, w, t, rgba);
    draw_rect(x, y + h - t, w, t, rgba);
    draw_rect(x, y + t, t, h - 2.0f * t, rgba);
    draw_rect(x + w - t, y + t, t, h - 2.0f * t, rgba);
}

static float measure_text(const char *s, float scale) {
    if (!s || !*s) return 0.0f;
    int len = (int)strlen(s);
    return (float)(len * 6 - 1) * scale;
}

static void draw_text(const char *s, float x, float y, float scale, uint32_t rgba, int align) {
    if (!s || !*s) return;
    float tw = measure_text(s, scale);
    float cx = x;
    if (align == 1) cx -= tw * 0.5f;
    else if (align == 2) cx -= tw;

    uint32_t shadow = 0x000000B0u | ((rgba & 0xFFu) >> 1);
    for (int pass = 0; pass < 2; pass++) {
        float px = cx + (pass == 0 ? scale * 0.45f : 0.0f);
        float py = y  + (pass == 0 ? scale * 0.45f : 0.0f);
        uint32_t col = (pass == 0) ? shadow : rgba;
        for (const char *p = s; *p; p++) {
            unsigned char ch = (unsigned char)toupper((unsigned char)*p);
            if (ch < 32u || ch > 95u) ch = '?';
            if (ch != ' ') {
                int gi = (int)(ch - 32u);
                int gx = (gi + 1) * 6;
                float u0 = ((float)gx + 0.05f) / (float)ATLAS_W;
                float u1 = ((float)(gx + 5) - 0.05f) / (float)ATLAS_W;
                float v0 = 1.05f / (float)ATLAS_H;
                float v1 = 7.95f / (float)ATLAS_H;
                push_quad(px, py, px + 5.0f * scale, py + 7.0f * scale, u0, v0, u1, v1, col);
            }
            px += 6.0f * scale;
        }
    }
}

typedef struct { float x, y, w, h; } UiRect;

#define VID_ROW_COUNT 9
static const char *const k_vid_names[VID_ROW_COUNT] = {
    "DISPLAY MODE",
    "SCREEN RESOLUTION",
    "ASPECT RATIO",
    "GRAPHICS QUALITY",
    "DRAW DISTANCE",
    "ANISOTROPIC FILTER",
    "CAMERA FOV",
    "FRAME RATE LIMIT",
    "VERTICAL SYNC (VSYNC)",
};

static UiRect vid_val_rect(int row) {
    return (UiRect){ 388.0f, 134.0f + (float)row * 46.0f, 520.0f, 36.0f };
}

static const UiRect k_btn_reset = { 494.0f, 648.0f, 200.0f, 42.0f };
static const UiRect k_btn_close = { 708.0f, 648.0f, 200.0f, 42.0f };
static const UiRect k_btn_top_x = { 820.0f,  72.0f,  92.0f, 32.0f };

static int   g_open = 0;              /* F3 PC DISPLAY overlay */
static int   g_focus_row = 0;         /* F3: 0..8 = rows, 9 = Reset, 10 = Close */
static float g_hover_dx = -1.0f, g_hover_dy = -1.0f;

/* In-game GRAPHICS SETTINGS integration (Video/Visuals options page) */
static int   g_video_menu_active = 0;      /* Visuals options page active */
static int   g_controls_menu_active = 0;   /* Controls options page active */
static int   g_main_options_active = 0;    /* main-menu Options flow active */
static int   g_pause_options_open = 0;     /* in-race pause IGM active */
static int   g_pause_options_level = 0;    /* 0 pause menu, 1 pause Options grid, 2 page */
static int   g_gfx_open = 0;
static int   g_gfx_focus = 0;         /* 0..8 = rows, 9 = Reset, 10 = Save & Back */
static float g_hover_lx = -1.0f, g_hover_ly = -1.0f;
static int   g_ui_mouse_captured = 0;

/* PC CONTROLS SETTINGS panel (keyboard + XInput/generic controller bindings) */
static int   g_ctl_open = 0;
static int   g_ctl_focus = 0;         /* cells row*2+col, then Reset, Save & Back */
static int   g_ctl_listen = 0;        /* 0 idle, 1 waiting for keyboard, 2 waiting for pad */
static int   g_ctl_listen_act = 0;
#define CTL_CELL_COUNT ((int)CTRL_ACT_COUNT * 2)
#define CTL_FOCUS_RESET (CTL_CELL_COUNT)
#define CTL_FOCUS_BACK  (CTL_CELL_COUNT + 1)

static int hit_rect(UiRect r, float x, float y) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

static void logical_size(float *w, float *h) {
    int gw = 768, gh = 1366;
    gl_win32_get_size(&gw, &gh);
    if (gw <= 0 || gh <= 0) { gw = 768; gh = 1366; }
    if (w) *w = (float)gh; /* landscape canvas width  (16:9 -> 1366) */
    if (h) *h = (float)gw; /* landscape canvas height (16:9 -> 768)  */
}

static UiRect video_button_rect(float W, float H) {
    float bw = W - 160.0f;
    if (bw > 440.0f) bw = 440.0f;
    if (bw < 260.0f) bw = 260.0f;
    return (UiRect){ (W - bw) * 0.5f, H - 100.0f, bw, 62.0f };
}
static UiRect controls_button_rect(float W, float H) {
    /* Compact button in the lower-left free area of both the main and pause
       Controls pages (the pause page has an extra "Custom" scheme button). */
    (void)W;
    return (UiRect){ 20.0f, H - 166.0f, 280.0f, 48.0f };
}

typedef struct {
    float W, H, cx, cy, cw, ch;
    UiRect rows[VID_ROW_COUNT];
    UiRect reset, back;
} GfxLayout;

static void gfx_layout(GfxLayout *L) {
    logical_size(&L->W, &L->H);
    L->cw = L->W - 96.0f;
    if (L->cw > 980.0f) L->cw = 980.0f;
    if (L->cw < 620.0f) L->cw = 620.0f;
    L->ch = 640.0f;
    if (L->ch > L->H - 40.0f) L->ch = L->H - 40.0f;
    L->cx = (L->W - L->cw) * 0.5f;
    L->cy = (L->H - L->ch) * 0.5f;
    float row_y = L->cy + 84.0f;
    for (int r = 0; r < VID_ROW_COUNT; r++) {
        L->rows[r] = (UiRect){ L->cx + 360.0f, row_y + (float)r * 44.0f, L->cw - 388.0f, 38.0f };
    }
    float bw = 250.0f, bh = 44.0f, gap = 24.0f;
    float bx = L->cx + (L->cw - (2.0f * bw + gap)) * 0.5f;
    float by = L->cy + L->ch - bh - 26.0f;
    L->reset = (UiRect){ bx, by, bw, bh };
    L->back  = (UiRect){ bx + bw + gap, by, bw, bh };
}

typedef struct {
    float W, H, cx, cy, cw, ch;
    UiRect cells[CTRL_ACT_COUNT][2];
    UiRect reset, back;
} CtlLayout;

static void ctl_layout(CtlLayout *L) {
    logical_size(&L->W, &L->H);
    L->cw = L->W - 96.0f;
    if (L->cw > 1180.0f) L->cw = 1180.0f;
    if (L->cw < 780.0f) L->cw = 780.0f;
    L->ch = 690.0f;
    if (L->ch > L->H - 24.0f) L->ch = L->H - 24.0f;
    L->cx = (L->W - L->cw) * 0.5f;
    L->cy = (L->H - L->ch) * 0.5f;
    float row_y = L->cy + 88.0f;
    float kb_x = L->cx + 290.0f;
    float avail = L->cw - 312.0f;
    float kb_w = (avail - 16.0f) * 0.5f;
    if (kb_w < 100.0f) kb_w = 100.0f;
    float pad_x = kb_x + kb_w + 16.0f;
    float pad_w = L->cx + L->cw - 24.0f - pad_x;
    if (pad_w < 100.0f) pad_w = 100.0f;
    for (int r = 0; r < (int)CTRL_ACT_COUNT; r++) {
        float y = row_y + (float)r * 44.0f;
        L->cells[r][0] = (UiRect){ kb_x, y, kb_w, 40.0f };      /* keyboard binding */
        L->cells[r][1] = (UiRect){ pad_x, y, pad_w, 40.0f };    /* controller binding */
    }
    float bw = 250.0f, bh = 44.0f, gap = 24.0f;
    float bx = L->cx + (L->cw - (2.0f * bw + gap)) * 0.5f;
    float by = L->cy + L->ch - bh - 24.0f;
    L->reset = (UiRect){ bx, by, bw, bh };
    L->back  = (UiRect){ bx + bw + gap, by, bw, bh };
}

static const char *const k_vid_hints[VID_ROW_COUNT] = {
    "WINDOWED OR BORDERLESS FULLSCREEN",
    "DISPLAY OUTPUT RESOLUTION (MONITOR NATIVE RECOMMENDED)",
    "ASPECT RATIO OF THE GAME VIEWPORT",
    "SHADER PRECISION, TEXTURE MIP FILTER AND LOD DETAIL",
    "OBJECT CULLING AND FAR CLIP DISTANCE",
    "ANISOTROPIC TEXTURE FILTERING LEVEL",
    "CAMERA FIELD OF VIEW MULTIPLIER",
    "MAXIMUM FRAME RATE (UNLIMITED = NO FRAME CAP)",
    "WAIT FOR VERTICAL BLANK (SYNC WITH MONITOR)",
};

void pc_ui_open(void)   { g_open = 1; g_gfx_open = 0; g_ctl_open = 0; g_ctl_listen = 0; g_ui_mouse_captured = 0; g_hover_dx = -1.0f; g_hover_dy = -1.0f; }
void pc_ui_close(void)  { g_open = 0; g_ui_mouse_captured = 0; }
void pc_ui_toggle(void) {
    if (g_open) {
        g_open = 0;
        g_ui_mouse_captured = 0;
    } else {
        g_open = 1;
        g_gfx_open = 0;
        g_ctl_open = 0;
        g_ctl_listen = 0;
        g_ui_mouse_captured = 0;
        g_hover_dx = -1.0f;
        g_hover_dy = -1.0f;
    }
}
int  pc_ui_is_open(void){ return g_open || g_gfx_open || g_ctl_open; }

void pc_ui_set_video_menu_active(int active) {
    if (active) {
        g_video_menu_active = 1;
        g_controls_menu_active = 0;
    } else {
        g_video_menu_active = 0;
        g_gfx_open = 0;
        g_hover_lx = -1.0f;
        g_hover_ly = -1.0f;
    }
}
int  pc_ui_video_menu_active(void) { return g_video_menu_active; }
int  pc_ui_controls_menu_active(void) { return g_controls_menu_active; }
void pc_ui_set_controls_menu_active(int active) {
    if (active) {
        g_controls_menu_active = 1;
        g_video_menu_active = 0;
    } else {
        g_controls_menu_active = 0;
        g_ctl_open = 0;
        g_ctl_listen = 0;
        g_hover_lx = -1.0f;
        g_hover_ly = -1.0f;
    }
}
int  pc_ui_graphics_is_open(void)  { return g_gfx_open; }
void pc_ui_close_graphics(void)    { g_gfx_open = 0; g_ui_mouse_captured = 0; }
int  pc_ui_controls_is_open(void)  { return g_ctl_open; }
void pc_ui_close_controls(void)    { g_ctl_open = 0; g_ctl_listen = 0; g_ui_mouse_captured = 0; }

/* Main-menu Options page lifecycle (hooked GP_Option::ExecuteGPInit /
 * NativeBackFromOption) and in-race pause Options state. Page switches inside
 * the SWF are tracked from the host click coordinates because the Controls
 * page has no native callback of its own. */
void pc_ui_options_enter_main(void) {
    g_main_options_active = 1;
    g_pause_options_open = 0;
    g_pause_options_level = 0;
    g_video_menu_active = 0;
    g_controls_menu_active = 0;
    g_gfx_open = 0;
    g_ctl_open = 0;
    g_ctl_listen = 0;
    g_hover_lx = -1.0f;
    g_hover_ly = -1.0f;
}
void pc_ui_options_leave(void) {
    g_main_options_active = 0;
    g_pause_options_open = 0;
    g_pause_options_level = 0;
    g_video_menu_active = 0;
    g_controls_menu_active = 0;
    g_gfx_open = 0;
    g_ctl_open = 0;
    g_ctl_listen = 0;
    g_hover_lx = -1.0f;
    g_hover_ly = -1.0f;
}
void pc_ui_pause_state_changed(int open) {
    if (open) {
        if (!g_pause_options_open) {
            g_pause_options_open = 1;
            g_pause_options_level = 0;
        }
        g_video_menu_active = 0;
        g_controls_menu_active = 0;
    } else {
        g_pause_options_open = 0;
        g_pause_options_level = 0;
        g_video_menu_active = 0;
        g_controls_menu_active = 0;
        g_gfx_open = 0;
        g_ctl_open = 0;
        g_ctl_listen = 0;
    }
    g_hover_lx = -1.0f;
    g_hover_ly = -1.0f;
}

static void activate_focused(void) {
    if (g_focus_row >= 0 && g_focus_row < VID_ROW_COUNT) {
        video_step_setting(g_focus_row, +1);
    } else if (g_focus_row == 9) {
        video_reset_defaults();
        video_save();
        video_apply_display_mode();
    } else if (g_focus_row == 10) {
        pc_ui_close();
    }
}

static void activate_gfx_focused(void) {
    if (g_gfx_focus >= 0 && g_gfx_focus < VID_ROW_COUNT) {
        video_step_setting(g_gfx_focus, +1);
    } else if (g_gfx_focus == 9) {
        video_reset_defaults();
        video_save();
        video_apply_display_mode();
    } else if (g_gfx_focus == 10) {
        pc_ui_close_graphics();
    }
}

int pc_ui_handle_mouse(int action, int button, int host_x, int host_y) {
    double dx = 0.0, dy = 0.0;
    asphalt6_win_to_design((double)host_x, (double)host_y, &dx, &dy);
    float mx = (float)dx, my = (float)dy;
    g_hover_dx = mx;
    g_hover_dy = my;
    float lx = 0.0f, ly = 0.0f;
    win_to_logical((float)host_x, (float)host_y, &lx, &ly);
    g_hover_lx = lx;
    g_hover_ly = ly;

    if (g_open) {
        if (action == 0) g_ui_mouse_captured = 1;
        else if (action == 1) g_ui_mouse_captured = 0;
        if (action != 0) return 1;

        if (button == 0) {
            if (hit_rect(k_btn_top_x, mx, my) || hit_rect(k_btn_close, mx, my)) {
                pc_ui_close();
                return 1;
            }
            if (hit_rect(k_btn_reset, mx, my)) {
                g_focus_row = 9;
                video_reset_defaults();
                video_save();
                video_apply_display_mode();
                return 1;
            }
            for (int r = 0; r < VID_ROW_COUNT; r++) {
                UiRect vr = vid_val_rect(r);
                if (hit_rect(vr, mx, my)) {
                    g_focus_row = r;
                    int dir = (mx < vr.x + vr.w * 0.40f) ? -1 : +1;
                    video_step_setting(r, dir);
                    return 1;
                }
            }
        }
        return 1;
    }

    if (g_gfx_open) {
        if (action == 2) return 1;
        if (action == 1) { g_ui_mouse_captured = 0; return 1; }
        g_ui_mouse_captured = 1;
        if (button == 0) {
            GfxLayout L;
            gfx_layout(&L);
            if (hit_rect(L.back, lx, ly)) {
                pc_ui_close_graphics();
                return 1;
            }
            if (hit_rect(L.reset, lx, ly)) {
                g_gfx_focus = 9;
                video_reset_defaults();
                video_save();
                video_apply_display_mode();
                return 1;
            }
            for (int r = 0; r < VID_ROW_COUNT; r++) {
                UiRect vr = L.rows[r];
                if (hit_rect(vr, lx, ly)) {
                    g_gfx_focus = r;
                    int dir = (lx < vr.x + vr.w * 0.40f) ? -1 : +1;
                    video_step_setting(r, dir);
                    return 1;
                }
            }
        }
        return 1;
    }

    if (g_ctl_open) {
        if (action == 2) return 1;
        if (action == 1) { g_ui_mouse_captured = 0; return 1; }
        g_ui_mouse_captured = 1;
        if (button == 0) {
            CtlLayout L;
            ctl_layout(&L);
            if (hit_rect(L.back, lx, ly)) {
                controls_save();
                pc_ui_close_controls();
                return 1;
            }
            if (hit_rect(L.reset, lx, ly)) {
                controls_reset_defaults();
                controls_save();
                g_ctl_listen = 0;
                g_ctl_focus = CTL_FOCUS_RESET;
                return 1;
            }
            for (int r = 0; r < (int)CTRL_ACT_COUNT; r++) {
                for (int c = 0; c < 2; c++) {
                    if (hit_rect(L.cells[r][c], lx, ly)) {
                        g_ctl_focus = r * 2 + c;
                        g_ctl_listen_act = r;
                        g_ctl_listen = (c == 0) ? 1 : 2;
                        if (c == 1) controls_capture_reset();
                        return 1;
                    }
                }
            }
            if (g_ctl_listen) g_ctl_listen = 0;
        }
        return 1;
    }

    if (g_ui_mouse_captured) {
        if (action == 1) g_ui_mouse_captured = 0;
        return 1;
    }
    if (g_pause_options_open && overrides_race_pause_ui_state() == 0)
        pc_ui_pause_state_changed(0);

    if (action == 0 && button == 0) {
        float W = 1366.0f, H = 768.0f;
        logical_size(&W, &H);
        if (g_video_menu_active) {
            UiRect vb = video_button_rect(W, H);
            if (hit_rect(vb, lx, ly)) {
                g_gfx_open = 1;
                g_gfx_focus = 0;
                g_hover_lx = -1.0f;
                g_hover_ly = -1.0f;
                g_ui_mouse_captured = 1;
                return 1;
            }
        }
        if (g_controls_menu_active) {
            UiRect cb = controls_button_rect(W, H);
            if (hit_rect(cb, lx, ly)) {
                g_ctl_open = 1;
                g_ctl_focus = 0;
                g_ctl_listen = 0;
                g_ctl_listen_act = 0;
                controls_capture_reset();
                g_hover_lx = -1.0f;
                g_hover_ly = -1.0f;
                g_ui_mouse_captured = 1;
                return 1;
            }
        }
        /* Track Options sub-page navigation in design (1024x768) coords; the
           click still passes through to the game's Flash UI below. */
        int back = (mx <= 130.0f && my <= 140.0f);
        if (g_main_options_active) {
            if (back) {
                if (g_video_menu_active || g_controls_menu_active) {
                    g_video_menu_active = 0;
                    g_controls_menu_active = 0;
                    g_gfx_open = 0;
                    g_hover_lx = -1.0f;
                    g_hover_ly = -1.0f;
                }
            } else if (!g_video_menu_active && !g_controls_menu_active) {
                if (mx >= 200.0f && mx <= 530.0f && my >= 60.0f && my <= 345.0f) {
                    g_controls_menu_active = 1; /* Controls card (top-left) */
                } else if (mx >= 595.0f && mx <= 920.0f && my >= 60.0f && my <= 345.0f) {
                    g_video_menu_active = 1;    /* Visuals card (top-right) */
                } else if (mx >= 200.0f && mx <= 920.0f && my >= 395.0f && my <= 700.0f) {
                    g_video_menu_active = 0;    /* Sounds / Language */
                    g_controls_menu_active = 0;
                }
            }
        } else if (g_pause_options_open) {
            if (g_pause_options_level == 0) {
                /* Pause menu list: Options row opens the in-race Options grid */
                if (mx >= 240.0f && mx <= 780.0f && my >= 330.0f && my <= 420.0f) {
                    g_pause_options_level = 1;
                    g_video_menu_active = 0;
                    g_controls_menu_active = 0;
                }
            } else if (g_pause_options_level == 1) {
                if (back) {
                    g_pause_options_level = 0;
                    g_video_menu_active = 0;
                    g_controls_menu_active = 0;
                } else if (mx >= 240.0f && mx <= 780.0f && my >= 115.0f && my <= 210.0f) {
                    g_pause_options_level = 2;
                    g_controls_menu_active = 1; /* Controls row */
                    g_video_menu_active = 0;
                } else if (mx >= 240.0f && mx <= 780.0f && my >= 253.0f && my <= 348.0f) {
                    g_pause_options_level = 2;
                    g_video_menu_active = 1;    /* Visuals row */
                    g_controls_menu_active = 0;
                } else if (mx >= 240.0f && mx <= 780.0f && my >= 390.0f && my <= 625.0f) {
                    g_pause_options_level = 2;  /* Sounds / Help */
                    g_video_menu_active = 0;
                    g_controls_menu_active = 0;
                }
            } else if (back) {
                g_pause_options_level = 1;
                g_video_menu_active = 0;
                g_controls_menu_active = 0;
                g_gfx_open = 0;
                g_ctl_open = 0;
                g_ctl_listen = 0;
            }
        }
    }
    return 0;
}

int pc_ui_handle_key(uint16_t vk, int is_down) {
    if (g_open) {
        if (!is_down) return 1;
        g_hover_dx = -1.0f;
        g_hover_dy = -1.0f;
        switch (vk) {
        case VK_ESCAPE:
        case VK_BACK:
            pc_ui_close();
            return 1;
        case VK_UP:
            if (g_focus_row > 0 && g_focus_row < VID_ROW_COUNT) g_focus_row--;
            else if (g_focus_row >= 9) g_focus_row = VID_ROW_COUNT - 1;
            else g_focus_row = 10;
            return 1;
        case VK_DOWN:
            if (g_focus_row >= 0 && g_focus_row < VID_ROW_COUNT - 1) g_focus_row++;
            else if (g_focus_row == VID_ROW_COUNT - 1) g_focus_row = 10;
            else g_focus_row = 0;
            return 1;
        case VK_LEFT:
            if (g_focus_row >= 0 && g_focus_row < VID_ROW_COUNT) video_step_setting(g_focus_row, -1);
            else if (g_focus_row == 10) g_focus_row = 9;
            return 1;
        case VK_RIGHT:
            if (g_focus_row >= 0 && g_focus_row < VID_ROW_COUNT) video_step_setting(g_focus_row, +1);
            else if (g_focus_row == 9) g_focus_row = 10;
            return 1;
        case VK_RETURN:
        case VK_SPACE:
            activate_focused();
            return 1;
        default:
            return 1;
        }
    }
    if (g_gfx_open) {
        if (!is_down) return 1;
        g_hover_lx = -1.0f;
        g_hover_ly = -1.0f;
        switch (vk) {
        case VK_ESCAPE:
        case VK_BACK:
            pc_ui_close_graphics();
            return 1;
        case VK_UP:
            if (g_gfx_focus > 0 && g_gfx_focus < VID_ROW_COUNT) g_gfx_focus--;
            else if (g_gfx_focus >= 9) g_gfx_focus = VID_ROW_COUNT - 1;
            else g_gfx_focus = 10;
            return 1;
        case VK_DOWN:
            if (g_gfx_focus >= 0 && g_gfx_focus < VID_ROW_COUNT - 1) g_gfx_focus++;
            else if (g_gfx_focus == VID_ROW_COUNT - 1) g_gfx_focus = 10;
            else g_gfx_focus = 0;
            return 1;
        case VK_LEFT:
            if (g_gfx_focus >= 0 && g_gfx_focus < VID_ROW_COUNT) video_step_setting(g_gfx_focus, -1);
            else if (g_gfx_focus == 10) g_gfx_focus = 9;
            return 1;
        case VK_RIGHT:
            if (g_gfx_focus >= 0 && g_gfx_focus < VID_ROW_COUNT) video_step_setting(g_gfx_focus, +1);
            else if (g_gfx_focus == 9) g_gfx_focus = 10;
            return 1;
        case VK_RETURN:
        case VK_SPACE:
            activate_gfx_focused();
            return 1;
        default:
            return 1;
        }
    }
    if (g_ctl_open) {
        if (!is_down) return 1;
        g_hover_lx = -1.0f;
        g_hover_ly = -1.0f;
        if (g_ctl_listen == 1) {
            if (vk == VK_ESCAPE) { g_ctl_listen = 0; return 1; }
            if (vk == VK_BACK) {
                controls_clear_key((CtrlAction)g_ctl_listen_act);
                controls_save();
                g_ctl_listen = 0;
                return 1;
            }
            if (vk != 0) {
                controls_bind_key((CtrlAction)g_ctl_listen_act, (int)vk);
                controls_save();
                g_ctl_listen = 0;
            }
            return 1;
        }
        if (g_ctl_listen == 2) {
            if (vk == VK_ESCAPE) g_ctl_listen = 0;
            return 1;
        }
        if (g_ctl_focus < 0) g_ctl_focus = 0;
        if (g_ctl_focus > CTL_FOCUS_BACK) g_ctl_focus = 0;
        switch (vk) {
        case VK_ESCAPE:
        case VK_BACK:
            controls_save();
            pc_ui_close_controls();
            return 1;
        case VK_UP:
            if (g_ctl_focus < CTL_CELL_COUNT) {
                int r = g_ctl_focus / 2, c = g_ctl_focus % 2;
                if (r > 0) g_ctl_focus = (r - 1) * 2 + c;
                else g_ctl_focus = CTL_FOCUS_BACK;
            } else {
                g_ctl_focus = ((int)CTRL_ACT_COUNT - 1) * 2;
            }
            return 1;
        case VK_DOWN:
            if (g_ctl_focus < CTL_CELL_COUNT) {
                int r = g_ctl_focus / 2, c = g_ctl_focus % 2;
                if (r < (int)CTRL_ACT_COUNT - 1) g_ctl_focus = (r + 1) * 2 + c;
                else g_ctl_focus = CTL_FOCUS_RESET;
            } else if (g_ctl_focus == CTL_FOCUS_RESET) {
                g_ctl_focus = CTL_FOCUS_BACK;
            } else {
                g_ctl_focus = 0;
            }
            return 1;
        case VK_LEFT:
            if (g_ctl_focus < CTL_CELL_COUNT) g_ctl_focus = (g_ctl_focus & ~1) | 0;
            else if (g_ctl_focus == CTL_FOCUS_BACK) g_ctl_focus = CTL_FOCUS_RESET;
            return 1;
        case VK_RIGHT:
            if (g_ctl_focus < CTL_CELL_COUNT) g_ctl_focus = (g_ctl_focus & ~1) | 1;
            else if (g_ctl_focus == CTL_FOCUS_RESET) g_ctl_focus = CTL_FOCUS_BACK;
            return 1;
        case VK_RETURN:
        case VK_SPACE:
            if (g_ctl_focus < CTL_CELL_COUNT) {
                int r = g_ctl_focus / 2, c = g_ctl_focus % 2;
                g_ctl_listen_act = r;
                g_ctl_listen = (c == 0) ? 1 : 2;
                if (c == 1) controls_capture_reset();
            } else if (g_ctl_focus == CTL_FOCUS_RESET) {
                controls_reset_defaults();
                controls_save();
            } else {
                controls_save();
                pc_ui_close_controls();
            }
            return 1;
        case VK_DELETE:
            if (g_ctl_focus < CTL_CELL_COUNT) {
                int r = g_ctl_focus / 2, c = g_ctl_focus % 2;
                if (c == 0) controls_clear_key((CtrlAction)r);
                else controls_clear_pad((CtrlAction)r);
                controls_save();
            }
            return 1;
        default:
            return 1;
        }
    }
    return 0;
}

static void build_f3_menu(void) {
    /* Backdrop & modal card inside 1024x768 coordinate frame */
    draw_rect(0.0f, 0.0f, 1024.0f, 768.0f, 0x050912C4u);
    draw_rect(90.0f, 60.0f, 844.0f, 648.0f, 0x0E1522EEu);
    draw_rect(90.0f, 60.0f, 844.0f,  56.0f, 0x162338FFu);
    draw_border(90.0f, 60.0f, 844.0f, 648.0f, 2.0f, 0x33AADDFFu);
    draw_rect(90.0f, 115.0f, 844.0f, 2.0f, 0xFFAA22CCu);

    draw_text("PC DISPLAY [F3]", 114.0f, 80.0f, 2.15f, 0x44EEFFFFu, 0);

    char stat[96];
    video_format_status_line(stat, sizeof(stat));
    draw_text(stat, 804.0f, 83.0f, 1.60f, 0x99DDFFFFu, 2);

    int x_hov = hit_rect(k_btn_top_x, g_hover_dx, g_hover_dy);
    draw_rect(k_btn_top_x.x, k_btn_top_x.y, k_btn_top_x.w, k_btn_top_x.h, x_hov ? 0x992222EEu : 0x331822EEu);
    draw_border(k_btn_top_x.x, k_btn_top_x.y, k_btn_top_x.w, k_btn_top_x.h, 1.5f, x_hov ? 0xFF6666FFu : 0x6688AAFFu);
    draw_text("CLOSE", k_btn_top_x.x + k_btn_top_x.w * 0.5f, k_btn_top_x.y + 10.0f, 1.8f, 0xFFFFFFFFu, 1);

    for (int r = 0; r < VID_ROW_COUNT; r++) {
        UiRect vr = vid_val_rect(r);
        int foc = (g_focus_row == r);
        int hov = !foc && hit_rect(vr, g_hover_dx, g_hover_dy);
        uint32_t lbl_bg = foc ? 0x1A2C46CCu : (hov ? 0x152236BBu : 0x101826AAu);
        uint32_t lbl_fg = foc ? 0xFFDD66FFu : (hov ? 0xEEF4FFFFu : 0xDDE6F2FFu);
        uint32_t val_bg = foc ? 0x1F3B5EEEu : (hov ? 0x192E48EEu : 0x142238EEu);
        uint32_t val_bd = foc ? 0x44DDFFFFu : (hov ? 0x3A6699FFu : 0x2E4A6EFFu);
        draw_rect(114.0f, vr.y, 260.0f, vr.h, lbl_bg);
        draw_text(k_vid_names[r], 126.0f, vr.y + 12.0f, 1.85f, lbl_fg, 0);

        draw_rect(vr.x, vr.y, vr.w, vr.h, val_bg);
        draw_border(vr.x, vr.y, vr.w, vr.h, 1.4f, val_bd);

        char lbl[96];
        video_format_button_label(r, lbl, sizeof(lbl));
        draw_text("<", vr.x + 22.0f, vr.y + 11.0f, 2.0f, foc ? 0xFFDD66FFu : 0x77AADDFFu, 1);
        draw_text(lbl, vr.x + vr.w * 0.5f, vr.y + 11.0f, 1.95f, foc ? 0xFFFFFFFFu : 0x99EEFFFFu, 1);
        draw_text(">", vr.x + vr.w - 22.0f, vr.y + 11.0f, 2.0f, foc ? 0xFFDD66FFu : 0x77AADDFFu, 1);
    }

    draw_rect(114.0f, 566.0f, 794.0f, 1.5f, 0x2A4160FFu);
    draw_text("DRAG WINDOW ANYTIME  -  F11 / ALT+ENTER = FULLSCREEN  -  ARROWS/CLICK TO ADJUST",
              512.0f, 580.0f, 1.55f, 0x88AACCFFu, 1);
    draw_text("WASD/ARROWS DRIVE  -  SPACE NITRO  -  SHIFT BRAKE  -  C CAMERA  -  ESC/P PAUSE",
              512.0f, 602.0f, 1.48f, 0x7799BBFFu, 1);
    draw_text("PC SETTINGS: OPTIONS > CONTROLS (KEYS/PAD) & OPTIONS > VISUALS (GRAPHICS) - ALSO IN PAUSE",
              512.0f, 624.0f, 1.34f, 0x6688AAFFu, 1);

    int rf = (g_focus_row == 9) || hit_rect(k_btn_reset, g_hover_dx, g_hover_dy);
    draw_rect(k_btn_reset.x, k_btn_reset.y, k_btn_reset.w, k_btn_reset.h, rf ? 0x4A2B18EEu : 0x251814EEu);
    draw_border(k_btn_reset.x, k_btn_reset.y, k_btn_reset.w, k_btn_reset.h, 1.5f, rf ? 0xFFAA33FFu : 0x775533FFu);
    draw_text("RESET DEFAULTS", k_btn_reset.x + k_btn_reset.w * 0.5f, k_btn_reset.y + 14.0f, 1.8f, 0xFFDD99FFu, 1);

    int cf = (g_focus_row == 10) || hit_rect(k_btn_close, g_hover_dx, g_hover_dy);
    draw_rect(k_btn_close.x, k_btn_close.y, k_btn_close.w, k_btn_close.h, cf ? 0x1A5238EEu : 0x123228EEu);
    draw_border(k_btn_close.x, k_btn_close.y, k_btn_close.w, k_btn_close.h, 1.5f, cf ? 0x44FFAAFFu : 0x339966FFu);
    draw_text("SAVE & BACK [ESC]", k_btn_close.x + k_btn_close.w * 0.5f, k_btn_close.y + 14.0f, 1.8f, 0xCCFFDDFFu, 1);
}

/* Full PC GRAPHICS SETTINGS screen opened from the in-game VIDEO page */
static void build_gfx_panel(void) {
    GfxLayout L;
    gfx_layout(&L);
    float W = L.W, H = L.H;

    /* Dark blue tech backdrop + subtle grid lines matching the Visuals page */
    draw_rect(0.0f, 0.0f, W, H, 0x04101EF2u);
    for (int i = 1; i < 16; i++) {
        float x = W * (float)i / 16.0f;
        draw_rect(x, 0.0f, 1.0f, H, 0x1C4A7A4Cu);
    }
    for (int j = 1; j < 9; j++) {
        float y = H * (float)j / 9.0f;
        draw_rect(0.0f, y, W, 1.0f, 0x1C4A7A4Cu);
    }

    /* Card shadow, body, header strip and cyan frame */
    draw_rect(L.cx + 7.0f, L.cy + 8.0f, L.cw, L.ch, 0x00000099u);
    draw_rect(L.cx, L.cy, L.cw, L.ch, 0x081A32F4u);
    draw_rect(L.cx, L.cy, L.cw, 62.0f, 0x10294AF8u);
    draw_border(L.cx, L.cy, L.cw, L.ch, 2.0f, 0x33BBEEFFu);
    draw_rect(L.cx, L.cy + 62.0f, L.cw, 2.0f, 0x33CCFFE0u);
    draw_rect(L.cx, L.cy, 18.0f, 3.0f, 0x77EEFFFFu);
    draw_rect(L.cx + L.cw - 18.0f, L.cy + L.ch - 3.0f, 18.0f, 3.0f, 0x77EEFFFFu);

    draw_text("GRAPHICS SETTINGS", L.cx + 28.0f, L.cy + 21.0f, 2.6f, 0x66EEFFFFu, 0);

    char stat[96];
    video_format_status_line(stat, sizeof(stat));
    draw_text(stat, L.cx + L.cw - 26.0f, L.cy + 27.0f, 1.5f, 0x99CCE8FFu, 2);

    for (int r = 0; r < VID_ROW_COUNT; r++) {
        UiRect vr = L.rows[r];
        int foc = (g_gfx_focus == r);
        int hov = !foc && hit_rect(vr, g_hover_lx, g_hover_ly);
        uint32_t lbl_bg = foc ? 0x14365ACC : (hov ? 0x102A48BBu : 0x0C1F38AAu);
        uint32_t lbl_fg = foc ? 0xFFDD66FFu : (hov ? 0xEEF4FFFFu : 0xDDE6F2FFu);
        uint32_t val_bg = foc ? 0x1F3B5EEEu : (hov ? 0x192E48EEu : 0x122036EEu);
        uint32_t val_bd = foc ? 0x55DDFFFFu : (hov ? 0x3A7AB8FFu : 0x2E5A8EFFu);

        draw_rect(L.cx + 28.0f, vr.y - 2.0f, 320.0f, vr.h + 4.0f, lbl_bg);
        if (foc) draw_rect(L.cx + 28.0f, vr.y - 2.0f, 5.0f, vr.h + 4.0f, 0xFFAA22FFu);
        draw_text(k_vid_names[r], L.cx + 44.0f, vr.y + 11.0f, 1.85f, lbl_fg, 0);

        draw_rect(vr.x, vr.y, vr.w, vr.h, val_bg);
        draw_border(vr.x, vr.y, vr.w, vr.h, 1.4f, val_bd);

        char lbl[96];
        video_format_button_label(r, lbl, sizeof(lbl));
        draw_text("<", vr.x + 22.0f, vr.y + 11.0f, 2.0f, foc ? 0xFFDD66FFu : 0x77AADDFFu, 1);
        draw_text(lbl, vr.x + vr.w * 0.5f, vr.y + 11.0f, 1.95f, foc ? 0xFFFFFFFFu : 0x99EEFFFFu, 1);
        draw_text(">", vr.x + vr.w - 22.0f, vr.y + 11.0f, 2.0f, foc ? 0xFFDD66FFu : 0x77AADDFFu, 1);
    }

    int hint_row = (g_gfx_focus >= 0 && g_gfx_focus < VID_ROW_COUNT) ? g_gfx_focus : 0;
    draw_text(k_vid_hints[hint_row], L.cx + L.cw * 0.5f, L.cy + 488.0f, 1.55f, 0x9CC4E8FFu, 1);
    draw_text("UP/DOWN SELECT  -  LEFT/RIGHT OR CLICK TO ADJUST  -  ESC BACK TO VIDEO",
              L.cx + L.cw * 0.5f, L.cy + 516.0f, 1.45f, 0x6E92B4FFu, 1);
    draw_rect(L.cx + 40.0f, L.cy + 548.0f, L.cw - 80.0f, 1.5f, 0x2A5A8AFFu);

    int rf = (g_gfx_focus == 9) || hit_rect(L.reset, g_hover_lx, g_hover_ly);
    draw_rect(L.reset.x, L.reset.y, L.reset.w, L.reset.h, rf ? 0x4A2B18EEu : 0x251814EEu);
    draw_border(L.reset.x, L.reset.y, L.reset.w, L.reset.h, 1.5f, rf ? 0xFFAA33FFu : 0x8A6633FFu);
    draw_text("RESET DEFAULTS", L.reset.x + L.reset.w * 0.5f, L.reset.y + 15.0f, 1.8f, 0xFFDD99FFu, 1);

    int cf = (g_gfx_focus == 10) || hit_rect(L.back, g_hover_lx, g_hover_ly);
    draw_rect(L.back.x, L.back.y, L.back.w, L.back.h, cf ? 0x1A5238EEu : 0x123228EEu);
    draw_border(L.back.x, L.back.y, L.back.w, L.back.h, 1.5f, cf ? 0x44FFAAFFu : 0x339966FFu);
    draw_text("SAVE & BACK [ESC]", L.back.x + L.back.w * 0.5f, L.back.y + 15.0f, 1.8f, 0xCCFFDDFFu, 1);
}

/* Native-styled in-game buttons placed at the bottom of the game's VIDEO page */
static void draw_video_button(UiRect b, const char *label, int hov) {
    draw_rect(b.x + 4.0f, b.y + 5.0f, b.w, b.h, 0x0000008Cu);
    draw_border(b.x - 2.0f, b.y - 2.0f, b.w + 4.0f, b.h + 4.0f, 1.0f, hov ? 0x88EEFF66u : 0x44AADD55u);
    draw_rect(b.x, b.y, b.w, b.h, hov ? 0x133E6AF8u : 0x0A2340F0u);
    draw_border(b.x, b.y, b.w, b.h, 2.0f, hov ? 0x77EEFFFFu : 0x33CCF0E8u);
    draw_rect(b.x + 16.0f, b.y + 6.0f, b.w - 32.0f, 1.5f, 0x66CCFFFFu);
    draw_rect(b.x + 16.0f, b.y + b.h - 8.0f, b.w - 32.0f, 1.0f, 0x2A77AACC);
    draw_rect(b.x, b.y, 5.0f, b.h, hov ? 0x66EEFFFFu : 0x33CCFFFFu);
    draw_rect(b.x + b.w - 5.0f, b.y, 5.0f, b.h, hov ? 0x66EEFFFFu : 0x33CCFFFFu);
    draw_rect(b.x + 9.0f, b.y + b.h * 0.5f - 1.0f, 14.0f, 2.0f, 0x44CCFFFFu);
    draw_rect(b.x + b.w - 23.0f, b.y + b.h * 0.5f - 1.0f, 14.0f, 2.0f, 0x44CCFFFFu);
    draw_text(label, b.x + b.w * 0.5f, b.y + (b.h - 7.0f * 2.10f) * 0.5f,
              2.10f, hov ? 0xFFFFFFFFu : 0xD8F4FFFFu, 1);
}

static void build_video_button(void) {
    float W = 1366.0f, H = 768.0f;
    logical_size(&W, &H);
    UiRect b = video_button_rect(W, H);
    draw_video_button(b, "GRAPHICS SETTINGS", hit_rect(b, g_hover_lx, g_hover_ly));
}
static void build_controls_button(void) {
    float W = 1366.0f, H = 768.0f;
    logical_size(&W, &H);
    UiRect b = controls_button_rect(W, H);
    draw_video_button(b, "CONTROLS SETTINGS", hit_rect(b, g_hover_lx, g_hover_ly));
}

/* PC CONTROLS SETTINGS panel: keyboard + controller bindings per action. */
static void build_ctl_panel(void) {
    CtlLayout L;
    ctl_layout(&L);
    float W = L.W, H = L.H;

    draw_rect(0.0f, 0.0f, W, H, 0x04101EF2u);
    for (int i = 1; i < 16; i++) {
        float x = W * (float)i / 16.0f;
        draw_rect(x, 0.0f, 1.0f, H, 0x1C4A7A4Cu);
    }
    for (int j = 1; j < 9; j++) {
        float y = H * (float)j / 9.0f;
        draw_rect(0.0f, y, W, 1.0f, 0x1C4A7A4Cu);
    }
    draw_rect(L.cx + 7.0f, L.cy + 8.0f, L.cw, L.ch, 0x00000099u);
    draw_rect(L.cx, L.cy, L.cw, L.ch, 0x081A32F4u);
    draw_rect(L.cx, L.cy, L.cw, 62.0f, 0x10294AF8u);
    draw_border(L.cx, L.cy, L.cw, L.ch, 2.0f, 0x33BBEEFFu);
    draw_rect(L.cx, L.cy + 62.0f, L.cw, 2.0f, 0x33CCFFE0u);
    draw_rect(L.cx, L.cy, 18.0f, 3.0f, 0x77EEFFFFu);
    draw_rect(L.cx + L.cw - 18.0f, L.cy + L.ch - 3.0f, 18.0f, 3.0f, 0x77EEFFFFu);

    draw_text("CONTROLS SETTINGS", L.cx + 28.0f, L.cy + 21.0f, 2.35f, 0x66EEFFFFu, 0);

    char padstat[64], stat[160];
    controls_pad_connected(padstat, sizeof(padstat));
    snprintf(stat, sizeof(stat), "PAD: %s", padstat);
    draw_text(stat, L.cx + L.cw - 26.0f, L.cy + 25.0f, 1.55f, 0x99CCE8FFu, 2);

    UiRect k0 = L.cells[0][0], p0 = L.cells[0][1];
    draw_text("ACTION", L.cx + 40.0f, L.cy + 68.0f, 1.55f, 0x7FB8E0FFu, 0);
    draw_text("KEYBOARD", k0.x + k0.w * 0.5f, L.cy + 68.0f, 1.55f, 0x7FB8E0FFu, 1);
    draw_text("CONTROLLER", p0.x + p0.w * 0.5f, L.cy + 68.0f, 1.55f, 0x7FB8E0FFu, 1);

    for (int r = 0; r < (int)CTRL_ACT_COUNT; r++) {
        UiRect lbl = { L.cx + 28.0f, L.cells[r][0].y, 250.0f, 40.0f };
        int row_focus = (g_ctl_focus == r * 2 || g_ctl_focus == r * 2 + 1);
        draw_rect(lbl.x, lbl.y, lbl.w, lbl.h, row_focus ? 0x14365ACC : 0x0C1F38AAu);
        if (row_focus) draw_rect(lbl.x, lbl.y, 5.0f, lbl.h, 0xFFAA22FFu);
        draw_text(controls_action_name((CtrlAction)r), lbl.x + 16.0f, lbl.y + 12.0f, 1.80f,
                  row_focus ? 0xFFDD66FFu : 0xDDE6F2FFu, 0);

        for (int c = 0; c < 2; c++) {
            UiRect vr = L.cells[r][c];
            int focus = (g_ctl_focus == r * 2 + c);
            int hov = !focus && hit_rect(vr, g_hover_lx, g_hover_ly);
            int listening = (g_ctl_listen != 0 && g_ctl_listen_act == r &&
                             ((c == 0 && g_ctl_listen == 1) || (c == 1 && g_ctl_listen == 2)));
            uint32_t bg = listening ? 0x3A2C10F2u : (focus ? 0x1F3B5EEEu : (hov ? 0x192E48EEu : 0x122036EEu));
            uint32_t bd = listening ? 0xFFCC33FFu : (focus ? 0x55DDFFFFu : (hov ? 0x3A7AB8FFu : 0x2E5A8EFFu));
            draw_rect(vr.x, vr.y, vr.w, vr.h, bg);
            draw_border(vr.x, vr.y, vr.w, vr.h, listening ? 2.2f : 1.4f, bd);

            char val[96];
            if (listening) {
                snprintf(val, sizeof(val), "%s", c == 0 ? "PRESS KEY..." : "PRESS PAD...");
            } else if (c == 0) {
                controls_format_keyboard((CtrlAction)r, val, sizeof(val));
            } else {
                controls_format_pad((CtrlAction)r, val, sizeof(val));
            }
            draw_text(val, vr.x + vr.w * 0.5f, vr.y + 12.0f, 1.75f,
                      listening ? 0xFFEE99FFu : (focus ? 0xFFFFFFFFu : 0xBBE8FFFFu), 1);
        }
    }

    const char *hint;
    if (g_ctl_listen == 1) hint = "PRESS ANY KEY TO BIND  -  ESC CANCEL  -  BACKSPACE CLEAR";
    else if (g_ctl_listen == 2) hint = "PRESS A CONTROLLER BUTTON / AXIS  -  ESC CANCEL";
    else hint = "CLICK A BINDING OR ARROWS + ENTER  -  DELETE CLEAR  -  ESC SAVE & BACK";
    draw_text(hint, L.cx + L.cw * 0.5f, L.cy + 494.0f, 1.55f, 0x9CC4E8FFu, 1);
    draw_text("KEYBOARD + CONTROLLER (XINPUT 1-4 / GENERIC JOYSTICK)  -  XINPUT OR ANY GAMEPAD",
              L.cx + L.cw * 0.5f, L.cy + 516.0f, 1.38f, 0x6E92B4FFu, 1);
    draw_rect(L.cx + 40.0f, L.cy + 546.0f, L.cw - 80.0f, 1.5f, 0x2A5A8AFFu);

    int rf = (g_ctl_focus == CTL_FOCUS_RESET) || hit_rect(L.reset, g_hover_lx, g_hover_ly);
    draw_rect(L.reset.x, L.reset.y, L.reset.w, L.reset.h, rf ? 0x4A2B18EEu : 0x251814EEu);
    draw_border(L.reset.x, L.reset.y, L.reset.w, L.reset.h, 1.5f, rf ? 0xFFAA33FFu : 0x8A6633FFu);
    draw_text("RESET DEFAULTS", L.reset.x + L.reset.w * 0.5f, L.reset.y + 15.0f, 1.8f, 0xFFDD99FFu, 1);

    int cf = (g_ctl_focus == CTL_FOCUS_BACK) || hit_rect(L.back, g_hover_lx, g_hover_ly);
    draw_rect(L.back.x, L.back.y, L.back.w, L.back.h, cf ? 0x1A5238EEu : 0x123228EEu);
    draw_border(L.back.x, L.back.y, L.back.w, L.back.h, 1.5f, cf ? 0x44FFAAFFu : 0x339966FFu);
    draw_text("SAVE & BACK [ESC]", L.back.x + L.back.w * 0.5f, L.back.y + 15.0f, 1.8f, 0xCCFFDDFFu, 1);
}

void pc_ui_render(void) {
    if (g_pause_options_open && overrides_race_pause_ui_state() == 0)
        pc_ui_pause_state_changed(0);
    int mode = 0;
    if (g_open) mode = 1;
    else if (g_gfx_open) mode = 2;
    else if (g_ctl_open) mode = 4;
    else if (g_video_menu_active) mode = 3;
    else if (g_controls_menu_active) mode = 5;
    else return;
    if (mode == 4 && g_ctl_listen == 2) {
        uint32_t padcode = 0;
        if (controls_take_pad_press(&padcode)) {
            controls_bind_pad((CtrlAction)g_ctl_listen_act, padcode);
            controls_save();
            g_ctl_listen = 0;
        }
    }
    if (!load_gl()) return;

    g_vcount = 0;
    g_coord_mode = (mode == 1) ? 0 : 1;
    if (mode == 1) build_f3_menu();
    else if (mode == 2) build_gfx_panel();
    else if (mode == 4) build_ctl_panel();
    else if (mode == 5) build_controls_button();
    else build_video_button();

    if (g_vcount <= 0) return;

    GLint prev_prog = 0, prev_fbo = 0, prev_ab = 0, prev_eb = 0, prev_tex0 = 0, prev_act = (GLint)GL_TEXTURE0;
    GLint prev_vp[4] = {0}, prev_cmask[4] = {1, 1, 1, 1};
    GLint prev_bsrc_rgb = (GLint)GL_SRC_ALPHA, prev_bdst_rgb = (GLint)GL_ONE_MINUS_SRC_ALPHA;
    GLint prev_bsrc_a   = (GLint)GL_SRC_ALPHA, prev_bdst_a   = (GLint)GL_ONE_MINUS_SRC_ALPHA;
    GLint va_en[3] = {0}, va_sz[3] = {4, 4, 4}, va_ty[3] = {GL_FLOAT, GL_FLOAT, GL_FLOAT};
    GLint va_norm[3] = {0}, va_st[3] = {0}, va_vb[3] = {0};
    void *va_ptr[3] = {NULL, NULL, NULL};

    q_glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    q_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    q_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_ab);
    q_glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &prev_eb);
    q_glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_act);
    q_glActiveTexture(GL_TEXTURE0);
    q_glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex0);
    q_glGetIntegerv(GL_VIEWPORT, prev_vp);
    q_glGetIntegerv(GL_COLOR_WRITEMASK, prev_cmask);
    q_glGetIntegerv(GL_BLEND_SRC_RGB, &prev_bsrc_rgb);
    q_glGetIntegerv(GL_BLEND_DST_RGB, &prev_bdst_rgb);
    q_glGetIntegerv(GL_BLEND_SRC_ALPHA, &prev_bsrc_a);
    q_glGetIntegerv(GL_BLEND_DST_ALPHA, &prev_bdst_a);
    for (GLuint i = 0u; i < 3u; i++) {
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &va_en[i]);
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &va_sz[i]);
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &va_ty[i]);
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &va_norm[i]);
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &va_st[i]);
        q_glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &va_vb[i]);
        q_glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &va_ptr[i]);
    }
    GLboolean had_blend   = q_glIsEnabled(GL_BLEND);
    GLboolean had_depth   = q_glIsEnabled(GL_DEPTH_TEST);
    GLboolean had_cull    = q_glIsEnabled(GL_CULL_FACE);
    GLboolean had_scissor = q_glIsEnabled(GL_SCISSOR_TEST);
    GLboolean had_stencil = q_glIsEnabled(GL_STENCIL_TEST);

    q_glBindFramebuffer(GL_FRAMEBUFFER, 0u);
    q_glViewport(0, 0, res_win_width(), res_win_height());
    q_glDisable(GL_DEPTH_TEST);
    q_glDisable(GL_CULL_FACE);
    q_glDisable(GL_SCISSOR_TEST);
    q_glDisable(GL_STENCIL_TEST);
    q_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    q_glEnable(GL_BLEND);
    q_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    q_glUseProgram(g_prog);
    q_glActiveTexture(GL_TEXTURE0);
    q_glBindTexture(GL_TEXTURE_2D, g_atlas_tex);
    if (g_u_tex >= 0) q_glUniform1i(g_u_tex, 0);

    q_glBindBuffer(GL_ARRAY_BUFFER, 0u);
    q_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0u);
    q_glEnableVertexAttribArray(0u);
    q_glEnableVertexAttribArray(1u);
    q_glEnableVertexAttribArray(2u);
    q_glVertexAttribPointer(0u, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(UiVert), &g_verts[0].x);
    q_glVertexAttribPointer(1u, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(UiVert), &g_verts[0].u);
    q_glVertexAttribPointer(2u, 4, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(UiVert), &g_verts[0].r);
    q_glDrawArrays(GL_TRIANGLES, 0, g_vcount);

    for (GLuint i = 0u; i < 3u; i++) {
        if (va_en[i]) q_glEnableVertexAttribArray(i);
        else          q_glDisableVertexAttribArray(i);
        q_glBindBuffer(GL_ARRAY_BUFFER, (GLuint)va_vb[i]);
        GLint sz = (va_sz[i] >= 1 && va_sz[i] <= 4) ? va_sz[i] : 4;
        GLenum ty = va_ty[i] ? (GLenum)va_ty[i] : GL_FLOAT;
        if (va_vb[i] != 0 || va_ptr[i] != NULL) {
            q_glVertexAttribPointer(i, sz, ty, (GLboolean)(va_norm[i] ? GL_TRUE : GL_FALSE),
                                    (GLsizei)va_st[i], va_ptr[i]);
        }
    }

    q_glActiveTexture(GL_TEXTURE0);
    q_glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex0);
    q_glActiveTexture((GLenum)prev_act);
    q_glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev_ab);
    q_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint)prev_eb);
    q_glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);
    q_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    q_glUseProgram((GLuint)prev_prog);
    q_glColorMask((GLboolean)prev_cmask[0], (GLboolean)prev_cmask[1],
                  (GLboolean)prev_cmask[2], (GLboolean)prev_cmask[3]);
    q_glBlendFuncSeparate((GLenum)prev_bsrc_rgb, (GLenum)prev_bdst_rgb,
                          (GLenum)prev_bsrc_a,   (GLenum)prev_bdst_a);
    if (!had_blend)  q_glDisable(GL_BLEND);
    if (had_depth)   q_glEnable(GL_DEPTH_TEST);
    if (had_cull)    q_glEnable(GL_CULL_FACE);
    if (had_scissor) q_glEnable(GL_SCISSOR_TEST);
    if (had_stencil) q_glEnable(GL_STENCIL_TEST);
}
