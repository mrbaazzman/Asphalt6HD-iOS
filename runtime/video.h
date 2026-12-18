#ifndef ASPHALT6_VIDEO_H
#define ASPHALT6_VIDEO_H

#include <stdint.h>

typedef enum {
    VID_ASPECT_AUTO = 0,
    VID_ASPECT_16_9 = 1,
    VID_ASPECT_16_10 = 2,
    VID_ASPECT_21_9 = 3,
    VID_ASPECT_4_3 = 4,
    VID_ASPECT_COUNT = 5
} VideoAspectMode;

typedef enum {
    VID_QUAL_LOW = 0,
    VID_QUAL_MEDIUM = 1,
    VID_QUAL_HIGH = 2,
    VID_QUAL_ULTRA = 3,
    VID_QUAL_COUNT = 4
} VideoQuality;

typedef enum {
    VID_DRAW_DEFAULT = 0,
    VID_DRAW_FAR = 1,
    VID_DRAW_VERY_FAR = 2,
    VID_DRAW_ULTRA = 3,
    VID_DRAW_COUNT = 4
} VideoDrawDistance;

typedef enum {
    VID_FOV_DEFAULT = 0,
    VID_FOV_WIDE = 1,
    VID_FOV_ULTRA_WIDE = 2,
    VID_FOV_COUNT = 3
} VideoFovMode;

void video_set_root(const char *root_dir);
void video_init(void);
void video_save(void);
void video_reset_defaults(void);

/* Startup/runtime display & resolution helpers */
int  video_wants_fullscreen(int cli_override);
void video_get_startup_size(int *w_out, int *h_out, int has_explicit_wh);
int  video_get_initial_vsync(void);
void video_apply_display_mode(void);
void video_notify_fullscreen(int fullscreen);
void video_notify_custom_size(int w, int h);
int  video_consume_ui_dirty(void);
void video_pace_frame(void);

/* UI getters & cyclers */
int  video_is_fullscreen(void);
int  video_get_res_index(void);
void video_get_res_dims(int idx, int *w_out, int *h_out);
int  video_get_aspect_mode(void);
int  video_get_fps_limit(void);
int  video_get_vsync(void);
int  video_get_quality(void);
int  video_get_draw_distance(void);
int  video_get_anisotropy(void);
int  video_get_fov_mode(void);

void video_cycle_display_mode(void);
void video_cycle_resolution(void);
void video_cycle_aspect(void);
void video_cycle_fps(void);
void video_cycle_vsync(void);
void video_cycle_quality(void);
void video_cycle_draw_distance(void);
void video_cycle_anisotropy(void);
void video_cycle_fov(void);
void video_step_setting(int row, int dir);

void video_format_button_label(int row, char *buf, int cap);
void video_format_status_line(char *buf, int cap);

/* Engine override helpers */
float video_get_far_multiplier(void);
float video_get_lod_multiplier(void);
float video_get_aspect_override(void);
void  video_get_viewport_rect(int win_w, int win_h, int *x_out, int *y_out, int *w_out, int *h_out);
float video_get_fov_multiplier(void);
float video_get_anisotropy_float(void);

#endif /* ASPHALT6_VIDEO_H */
