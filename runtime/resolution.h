#ifndef ASPHALT6_RESOLUTION_H
#define ASPHALT6_RESOLUTION_H

#define ASPHALT6_DEFAULT_W 1920
#define ASPHALT6_DEFAULT_H 1080
#define ASPHALT6_GUEST_W   768
#define ASPHALT6_GUEST_H   1024

/* Landscape logical design canvas matching rotated iPad 768x1024 */
#define ASPHALT6_DESIGN_W  1024
#define ASPHALT6_DESIGN_H  768

typedef struct Asphalt6Resolution {
    int design_w;     /* 1024 */
    int design_h;     /* 768 */
    int win_w;        /* host desktop client width */
    int win_h;        /* host desktop client height */
    int vp_x;         /* active presentation viewport inside win_w x win_h (GL bottom-left origin) */
    int vp_y_gl;
    int vp_y_top;     /* top-left origin for mouse hit-testing / overlay coords */
    int vp_w;
    int vp_h;
    int render_w;     /* portrait internal FBO width  (tracks vp_h up to GL_MAX_RENDERBUFFER_SIZE) */
    int render_h;     /* portrait internal FBO height (tracks vp_w up to GL_MAX_RENDERBUFFER_SIZE) */
    int max_rb_size;  /* queried GL_MAX_RENDERBUFFER_SIZE / GL_MAX_TEXTURE_SIZE cap */
} Asphalt6Resolution;

extern Asphalt6Resolution g_resolution;

void res_init_default(int *w_out, int *h_out);
void res_set_window_size(int w, int h);
void res_set_max_rb(int max_sz);
void res_recompute(void);

int  res_win_width(void);
int  res_win_height(void);
int  res_vp_width(void);
int  res_vp_height(void);
int  res_render_width(void);
int  res_render_height(void);
float res_active_aspect(void);

/* Desktop window (top-left origin) <-> 1024x768 landscape design canvas */
void asphalt6_win_to_design(double wx, double wy, double *dx, double *dy);
void asphalt6_design_to_win(double dx, double dy, double *wx, double *wy);

/* Desktop window (top-left origin) -> virtual iPad portrait UIKit (0..768, 0..1024) */
void asphalt6_win_to_guest_touch(float wx, float wy, float *vx, float *vy);

/* Landscape 1024x768 UI coordinate -> virtual iPad portrait UIKit (0..768, 0..1024) */
void asphalt6_design_to_guest_touch(float dx, float dy, float *vx, float *vy);

#endif /* ASPHALT6_RESOLUTION_H */
