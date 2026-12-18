#define _CRT_SECURE_NO_WARNINGS
#include "runtime/resolution.h"
#include "runtime/gl_win32.h"
#include "runtime/video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

Asphalt6Resolution g_resolution = {
    ASPHALT6_DESIGN_W, ASPHALT6_DESIGN_H,
    ASPHALT6_DEFAULT_W, ASPHALT6_DEFAULT_H,
    0, 0, 0, ASPHALT6_DEFAULT_W, ASPHALT6_DEFAULT_H,
    ASPHALT6_DEFAULT_H, ASPHALT6_DEFAULT_W,
    4096
};

void res_init_default(int *w_out, int *h_out) {
    int w = (w_out && *w_out >= 320) ? *w_out : ASPHALT6_DEFAULT_W;
    int h = (h_out && *h_out >= 240) ? *h_out : ASPHALT6_DEFAULT_H;
    const char *ew = getenv("ASPHALT6_W");
    const char *eh = getenv("ASPHALT6_H");
    if (!ew || !*ew) ew = getenv("ASPHALT6_WIDTH");
    if (!eh || !*eh) eh = getenv("ASPHALT6_HEIGHT");
    if (ew && atoi(ew) >= 320) w = atoi(ew);
    if (eh && atoi(eh) >= 240) h = atoi(eh);

    g_resolution.win_w = w;
    g_resolution.win_h = h;
    res_recompute();
    if (w_out) *w_out = w;
    if (h_out) *h_out = h;
}

void res_set_window_size(int w, int h) {
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    g_resolution.win_w = w;
    g_resolution.win_h = h;
    res_recompute();
}

void res_set_max_rb(int max_sz) {
    if (max_sz >= 1024 && max_sz <= 16384) {
        g_resolution.max_rb_size = max_sz;
        res_recompute();
    }
}

void res_recompute(void) {
    int ww = g_resolution.win_w > 0 ? g_resolution.win_w : ASPHALT6_DEFAULT_W;
    int wh = g_resolution.win_h > 0 ? g_resolution.win_h : ASPHALT6_DEFAULT_H;

    int vx = 0, vy_gl = 0, vw = ww, vh = wh;
    video_get_viewport_rect(ww, wh, &vx, &vy_gl, &vw, &vh);
    if (vw < 64) vw = 64;
    if (vh < 64) vh = 64;

    int vy_top = wh - (vy_gl + vh);
    if (vy_top < 0) vy_top = 0;

    g_resolution.vp_x = vx;
    g_resolution.vp_y_gl = vy_gl;
    g_resolution.vp_y_top = vy_top;
    g_resolution.vp_w = vw;
    g_resolution.vp_h = vh;

    /* Internal FBO is rotated -90 deg portrait: width=vh, height=vw.
     * Default 4x supersampling renders 8K internal 3D (7680x4320 at 1080p output)
     * for crisp native 1080p; ASPHALT6_SSAA=1..4 overrides the supersampling factor. */
    int ssaa = 4;
    const char *es = getenv("ASPHALT6_SSAA");
    if (es && *es) ssaa = atoi(es);
    if (ssaa < 1) ssaa = 1;
    if (ssaa > 4) ssaa = 4;

    int cap = g_resolution.max_rb_size > 0 ? g_resolution.max_rb_size : 4096;
    while (ssaa > 1 && (vh * ssaa > cap || vw * ssaa > cap)) {
        ssaa--;
    }

    int rw = vh * ssaa;
    int rh = vw * ssaa;
    if (rw > cap || rh > cap) {
        double scale = (double)cap / (double)(rw > rh ? rw : rh);
        rw = (int)floor((double)rw * scale + 0.5);
        rh = (int)floor((double)rh * scale + 0.5);
    }
    if (rw < 64) rw = 64;
    if (rh < 64) rh = 64;

    g_resolution.render_w = rw;
    g_resolution.render_h = rh;
}

int res_win_width(void)    { return g_resolution.win_w; }
int res_win_height(void)   { return g_resolution.win_h; }
int res_vp_width(void)     { return g_resolution.vp_w; }
int res_vp_height(void)    { return g_resolution.vp_h; }
int res_render_width(void) { return g_resolution.render_w; }
int res_render_height(void){ return g_resolution.render_h; }

float res_active_aspect(void) {
    float ov = video_get_aspect_override();
    if (ov > 0.1f) return ov;
    int vw = g_resolution.vp_w > 0 ? g_resolution.vp_w : ASPHALT6_DEFAULT_W;
    int vh = g_resolution.vp_h > 0 ? g_resolution.vp_h : ASPHALT6_DEFAULT_H;
    return (float)vw / (float)vh;
}

void asphalt6_win_to_design(double wx, double wy, double *dx, double *dy) {
    double vw = (double)(g_resolution.vp_w > 0 ? g_resolution.vp_w : 1);
    double vh = (double)(g_resolution.vp_h > 0 ? g_resolution.vp_h : 1);
    double u = (wx - (double)g_resolution.vp_x) / vw;
    double v = (wy - (double)g_resolution.vp_y_top) / vh;
    if (dx) *dx = u * (double)g_resolution.design_w;
    if (dy) *dy = v * (double)g_resolution.design_h;
}

void asphalt6_design_to_win(double dx, double dy, double *wx, double *wy) {
    double vw = (double)(g_resolution.vp_w > 0 ? g_resolution.vp_w : 1);
    double vh = (double)(g_resolution.vp_h > 0 ? g_resolution.vp_h : 1);
    if (wx) *wx = (double)g_resolution.vp_x + (dx / (double)g_resolution.design_w) * vw;
    if (wy) *wy = (double)g_resolution.vp_y_top + (dy / (double)g_resolution.design_h) * vh;
}

void asphalt6_win_to_guest_touch(float wx, float wy, float *vx, float *vy) {
    int gw = ASPHALT6_GUEST_W, gh = ASPHALT6_GUEST_H;
    gl_win32_get_size(&gw, &gh);
    double vw = (double)(g_resolution.vp_w > 0 ? g_resolution.vp_w : 1);
    double vh = (double)(g_resolution.vp_h > 0 ? g_resolution.vp_h : 1);
    double nx = ((double)wx - (double)g_resolution.vp_x) / vw;
    double ny = ((double)wy - (double)g_resolution.vp_y_top) / vh;
    if (nx < 0.0) nx = 0.0; else if (nx > 1.0) nx = 1.0;
    if (ny < 0.0) ny = 0.0; else if (ny > 1.0) ny = 1.0;
    if (vx) *vx = (float)((1.0 - ny) * (double)gw);
    if (vy) *vy = (float)(nx * (double)gh);
}

void asphalt6_design_to_guest_touch(float dx, float dy, float *vx, float *vy) {
    int gw = ASPHALT6_GUEST_W, gh = ASPHALT6_GUEST_H;
    gl_win32_get_size(&gw, &gh);
    double nx = (double)dx / (double)ASPHALT6_DESIGN_W;
    double ny = (double)dy / (double)ASPHALT6_DESIGN_H;
    if (vx) *vx = (float)((1.0 - ny) * (double)gw);
    if (vy) *vy = (float)(nx * (double)gh);
}
