#ifndef ASPHALT6_GL_WIN32_H
#define ASPHALT6_GL_WIN32_H

#include "runtime/cpu.h"
#include <stdint.h>

typedef void (*TouchEventCb)(int phase, int pointer_id, float x, float y);
typedef void (*KeyEventCb)(int vk, int down);

void gl_win32_set_config(int width, int height, int headless, int max_frames, const char *capture_dir);
void gl_win32_set_fullscreen(int fullscreen);
void gl_win32_set_capture_step(int step);
void gl_win32_win_to_guest(float wx, float wy, float *vx, float *vy);
void gl_win32_design_to_guest(float dx, float dy, float *vx, float *vy);
int  gl_win32_init(const char *angle_dir, const char *title);
void gl_win32_shutdown(void);
void gl_win32_swap(void);
int  gl_win32_poll_events(TouchEventCb touch_cb, KeyEventCb key_cb);
void gl_win32_get_size(int *w, int *h);
uint32_t gl_win32_frame_count(void);
uint32_t gl_win32_bound_fbo(void);

/* Display / monitor / VSync controls used by video.c & main_win32.c */
void gl_win32_enable_dpi_awareness(void);
void gl_win32_query_monitor_size(int *w_out, int *h_out);
void gl_win32_apply_display_mode(int fullscreen, int w, int h);
void gl_win32_toggle_fullscreen(void);
void gl_win32_set_vsync(int interval);
void gl_win32_on_resolution_changed(void);
void gl_win32_force_f3_toggle(void);
void *gl_win32_get_gles_proc(const char *name);
int  gl_win32_msaa_samples(void);

/* EAGL / CAEAGLLayer bridge hooks */
void gl_win32_bind_drawable_rbo(uint32_t target, int *out_w, int *out_h);
void gl_win32_set_renderbuffer_storage(uint32_t target);

/* GLES2 + OES dispatch */
int gl_win32_dispatch(Cpu *c, uint8_t *mem, const char *sym);

#endif /* ASPHALT6_GL_WIN32_H */
