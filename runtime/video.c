#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "runtime/gl_win32.h"
#include "runtime/resolution.h"
#include "runtime/video.h"

typedef struct { int w; int h; const char *label; } ResPreset;

static const ResPreset k_res_presets[] = {
    { 1920, 1080, "1920X1080" },
    { 1280,  720, "1280X720"  },
    { 1600,  900, "1600X900"  },
    { 2560, 1440, "2560X1440" },
    { 3840, 2160, "3840X2160" },
    { 1280,  800, "1280X800"  },
    { 1920, 1200, "1920X1200" },
    { 2560, 1080, "2560X1080" },
    { 3440, 1440, "3440X1440" },
    { 1024,  768, "1024X768"  },
    {    0,    0, "MONITOR NATIVE" },
};
#define NUM_RES_PRESETS ((int)(sizeof(k_res_presets) / sizeof(k_res_presets[0])))

static const int k_fps_limits[] = { 60, 30, 120, 144, 0 };
#define NUM_FPS_LIMITS ((int)(sizeof(k_fps_limits) / sizeof(k_fps_limits[0])))

static const int k_aniso_levels[] = { 1, 2, 4, 8, 16 };
#define NUM_ANISO_LEVELS ((int)(sizeof(k_aniso_levels) / sizeof(k_aniso_levels[0])))

static int g_fullscreen = 1;
static int g_res_idx = 10; /* MONITOR NATIVE: always use the active monitor's native resolution */
static int g_aspect_mode = VID_ASPECT_16_9; /* Widescreen 16:9 fullscreen default (native monitor) */
static int g_fps_idx = 0; /* 60 */
static int g_vsync = 1;
static int g_quality = VID_QUAL_ULTRA;
static int g_draw_dist = VID_DRAW_ULTRA;
static int g_aniso_idx = 4; /* 16x */
static int g_fov_mode = VID_FOV_DEFAULT;
static int g_custom_w = 0, g_custom_h = 0;

static volatile int g_ui_dirty = 0;
static int g_init_done = 0;
static char g_root_dir[MAX_PATH] = ".";

void video_set_root(const char *root_dir) {
    if (root_dir && *root_dir) {
        snprintf(g_root_dir, sizeof(g_root_dir), "%s", root_dir);
    }
}

static void get_cfg_path(char *out, size_t cap, int create_dirs) {
    char ud_dir[MAX_PATH + 32];
    struct stat st;
    snprintf(ud_dir, sizeof(ud_dir), "%s\\build\\userdata", g_root_dir);
    if (stat(ud_dir, &st) == 0) {
        snprintf(out, cap, "%s\\video.cfg", ud_dir);
        return;
    }
    char b_dir[MAX_PATH + 32];
    snprintf(b_dir, sizeof(b_dir), "%s\\build", g_root_dir);
    if (stat(b_dir, &st) == 0) {
        if (create_dirs) CreateDirectoryA(ud_dir, NULL);
        snprintf(out, cap, "%s\\video.cfg", ud_dir);
        return;
    }
    snprintf(ud_dir, sizeof(ud_dir), "%s\\userdata", g_root_dir);
    if (create_dirs) CreateDirectoryA(ud_dir, NULL);
    snprintf(out, cap, "%s\\video.cfg", ud_dir);
}

void video_reset_defaults(void) {
    g_fullscreen = 1;
    g_res_idx = 10; /* MONITOR NATIVE */
    g_aspect_mode = VID_ASPECT_16_9;
    g_fps_idx = 0;
    g_vsync = 1;
    g_quality = VID_QUAL_ULTRA;
    g_draw_dist = VID_DRAW_ULTRA;
    g_aniso_idx = 4;
    g_fov_mode = VID_FOV_DEFAULT;
    g_custom_w = 0;
    g_custom_h = 0;
    g_ui_dirty = 1;
}

static void video_load(void) {
    video_reset_defaults();
    char path[MAX_PATH + 64];
    get_cfg_path(path, sizeof(path), 0);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char k[64];
        int v = 0;
        if (sscanf(line, "%63s %d", k, &v) != 2) continue;
        if (strcmp(k, "fullscreen") == 0) g_fullscreen = v ? 1 : 0;
        else if (strcmp(k, "res_idx") == 0 && v >= 0 && v < NUM_RES_PRESETS) g_res_idx = v;
        else if (strcmp(k, "aspect") == 0 && v >= 0 && v < VID_ASPECT_COUNT) g_aspect_mode = v;
        else if (strcmp(k, "fps_idx") == 0 && v >= 0 && v < NUM_FPS_LIMITS) g_fps_idx = v;
        else if (strcmp(k, "vsync") == 0) g_vsync = v ? 1 : 0;
        else if (strcmp(k, "quality") == 0 && v >= 0 && v < VID_QUAL_COUNT) g_quality = v;
        else if (strcmp(k, "draw_dist") == 0 && v >= 0 && v < VID_DRAW_COUNT) g_draw_dist = v;
        else if (strcmp(k, "aniso_idx") == 0 && v >= 0 && v < NUM_ANISO_LEVELS) g_aniso_idx = v;
        else if (strcmp(k, "fov") == 0 && v >= 0 && v < VID_FOV_COUNT) g_fov_mode = v;
    }
    fclose(f);
}

void video_save(void) {
    char path[MAX_PATH + 64];
    get_cfg_path(path, sizeof(path), 1);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "fullscreen %d\nres_idx %d\naspect %d\nfps_idx %d\nvsync %d\n"
               "quality %d\ndraw_dist %d\naniso_idx %d\nfov %d\n",
            g_fullscreen, g_res_idx, g_aspect_mode, g_fps_idx, g_vsync,
            g_quality, g_draw_dist, g_aniso_idx, g_fov_mode);
    fclose(f);
}

void video_init(void) {
    if (g_init_done) return;
    g_init_done = 1;
    video_load();
    const char *e;
    if ((e = getenv("ASPHALT6_QUALITY")) != NULL && *e) {
        int q = atoi(e);
        if (q >= 0 && q < VID_QUAL_COUNT) g_quality = q;
    }
    if ((e = getenv("ASPHALT6_DRAW_DIST")) != NULL && *e) {
        int d = atoi(e);
        if (d >= 0 && d < VID_DRAW_COUNT) g_draw_dist = d;
    }
    if ((e = getenv("ASPHALT6_ANISO")) != NULL && *e) {
        int a = atoi(e);
        for (int i = 0; i < NUM_ANISO_LEVELS; i++) {
            if (k_aniso_levels[i] == a) { g_aniso_idx = i; break; }
        }
    }
    if ((e = getenv("ASPHALT6_FPS")) != NULL && *e) {
        int f = atoi(e);
        for (int i = 0; i < NUM_FPS_LIMITS; i++) {
            if (k_fps_limits[i] == f) { g_fps_idx = i; break; }
        }
    }
    if ((e = getenv("ASPHALT6_VSYNC")) != NULL && *e) g_vsync = atoi(e) ? 1 : 0;
    if ((e = getenv("ASPHALT6_ASPECT")) != NULL && *e) {
        int a = atoi(e);
        if (a >= 0 && a < VID_ASPECT_COUNT) g_aspect_mode = a;
    }
    if ((e = getenv("ASPHALT6_FOV")) != NULL && *e) {
        int fv = atoi(e);
        if (fv >= 0 && fv < VID_FOV_COUNT) g_fov_mode = fv;
    }
    timeBeginPeriod(1);
}

int video_wants_fullscreen(int cli_override) {
    video_init();
    if (cli_override >= 0) return cli_override ? 1 : 0;
    const char *ef = getenv("ASPHALT6_FULLSCREEN");
    if (ef && *ef) return atoi(ef) != 0;
    const char *ew = getenv("ASPHALT6_WINDOWED");
    if (ew && atoi(ew) != 0) return 0;
    return g_fullscreen;
}

void video_get_startup_size(int *w_out, int *h_out, int has_explicit_wh) {
    video_init();
    if (!has_explicit_wh && g_res_idx >= 0 && g_res_idx < NUM_RES_PRESETS) {
        int w = k_res_presets[g_res_idx].w;
        int h = k_res_presets[g_res_idx].h;
        if (w <= 0 || h <= 0) gl_win32_query_monitor_size(&w, &h);
        if (w_out) *w_out = w;
        if (h_out) *h_out = h;
    }
}

int video_get_initial_vsync(void) {
    video_init();
    return g_vsync;
}

void video_apply_display_mode(void) {
    int w = k_res_presets[g_res_idx].w;
    int h = k_res_presets[g_res_idx].h;
    if (w <= 0 || h <= 0) gl_win32_query_monitor_size(&w, &h);
    g_custom_w = 0;
    g_custom_h = 0;
    gl_win32_apply_display_mode(g_fullscreen, w, h);
    gl_win32_set_vsync(g_vsync);
    g_ui_dirty = 1;
}

void video_notify_fullscreen(int fullscreen) {
    g_fullscreen = fullscreen ? 1 : 0;
    video_save();
    g_ui_dirty = 1;
}

void video_notify_custom_size(int w, int h) {
    if (w > 0 && h > 0) {
        g_custom_w = w;
        g_custom_h = h;
    }
    g_ui_dirty = 1;
}

int video_consume_ui_dirty(void) {
    int d = g_ui_dirty;
    g_ui_dirty = 0;
    return d;
}

void video_pace_frame(void) {
    int limit = k_fps_limits[g_fps_idx];
    if (limit <= 0) return;
    static LARGE_INTEGER freq = {{0}}, prev = {{0}};
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&prev);
        return;
    }
    double target_s = 1.0 / (double)limit;
    for (;;) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - prev.QuadPart) / (double)freq.QuadPart;
        if (dt >= target_s) {
            /* Advance stably while preventing catch-up bursts after long pauses */
            if (dt > target_s * 3.0) prev = now;
            else prev.QuadPart += (LONGLONG)(target_s * (double)freq.QuadPart);
            break;
        }
        double rem_ms = (target_s - dt) * 1000.0;
        if (rem_ms > 2.0) Sleep(1);
        else SwitchToThread();
    }
}

int video_is_fullscreen(void) { return g_fullscreen; }
int video_get_res_index(void) { return g_res_idx; }
void video_get_res_dims(int idx, int *w_out, int *h_out) {
    if (idx < 0 || idx >= NUM_RES_PRESETS) idx = 0;
    int w = k_res_presets[idx].w, h = k_res_presets[idx].h;
    if (w <= 0 || h <= 0) gl_win32_query_monitor_size(&w, &h);
    if (w_out) *w_out = w;
    if (h_out) *h_out = h;
}
int video_get_aspect_mode(void)   { return g_aspect_mode; }
int video_get_fps_limit(void)     { return k_fps_limits[g_fps_idx]; }
int video_get_vsync(void)         { return g_vsync; }
int video_get_quality(void)       { return g_quality; }
int video_get_draw_distance(void) { return g_draw_dist; }
int video_get_anisotropy(void)    { return k_aniso_levels[g_aniso_idx]; }
int video_get_fov_mode(void)      { return g_fov_mode; }

void video_cycle_display_mode(void) {
    g_fullscreen = !g_fullscreen;
    video_save();
    video_apply_display_mode();
}
void video_cycle_resolution(void) {
    g_res_idx = (g_res_idx + 1) % NUM_RES_PRESETS;
    video_save();
    video_apply_display_mode();
}
void video_cycle_aspect(void) {
    g_aspect_mode = (g_aspect_mode + 1) % VID_ASPECT_COUNT;
    video_save();
    res_recompute();
    gl_win32_on_resolution_changed();
    g_ui_dirty = 1;
}
void video_cycle_fps(void) {
    g_fps_idx = (g_fps_idx + 1) % NUM_FPS_LIMITS;
    video_save();
    g_ui_dirty = 1;
}
void video_cycle_vsync(void) {
    g_vsync = !g_vsync;
    video_save();
    gl_win32_set_vsync(g_vsync);
    g_ui_dirty = 1;
}
void video_cycle_quality(void) {
    g_quality = (g_quality + 1) % VID_QUAL_COUNT;
    video_save();
    g_ui_dirty = 1;
}
void video_cycle_draw_distance(void) {
    g_draw_dist = (g_draw_dist + 1) % VID_DRAW_COUNT;
    video_save();
    g_ui_dirty = 1;
}
void video_cycle_anisotropy(void) {
    g_aniso_idx = (g_aniso_idx + 1) % NUM_ANISO_LEVELS;
    video_save();
    g_ui_dirty = 1;
}
void video_cycle_fov(void) {
    g_fov_mode = (g_fov_mode + 1) % VID_FOV_COUNT;
    video_save();
    g_ui_dirty = 1;
}

void video_step_setting(int row, int dir) {
    int d = (dir < 0) ? -1 : 1;
    switch (row) {
    case 0: video_cycle_display_mode(); return;
    case 1:
        g_res_idx = (g_res_idx + d + NUM_RES_PRESETS) % NUM_RES_PRESETS;
        video_save();
        video_apply_display_mode();
        return;
    case 2:
        g_aspect_mode = (g_aspect_mode + d + VID_ASPECT_COUNT) % VID_ASPECT_COUNT;
        video_save();
        res_recompute();
        gl_win32_on_resolution_changed();
        g_ui_dirty = 1;
        return;
    case 3:
        g_quality = (g_quality + d + VID_QUAL_COUNT) % VID_QUAL_COUNT;
        video_save();
        g_ui_dirty = 1;
        return;
    case 4:
        g_draw_dist = (g_draw_dist + d + VID_DRAW_COUNT) % VID_DRAW_COUNT;
        video_save();
        g_ui_dirty = 1;
        return;
    case 5:
        g_aniso_idx = (g_aniso_idx + d + NUM_ANISO_LEVELS) % NUM_ANISO_LEVELS;
        video_save();
        g_ui_dirty = 1;
        return;
    case 6:
        g_fov_mode = (g_fov_mode + d + VID_FOV_COUNT) % VID_FOV_COUNT;
        video_save();
        g_ui_dirty = 1;
        return;
    case 7:
        g_fps_idx = (g_fps_idx + d + NUM_FPS_LIMITS) % NUM_FPS_LIMITS;
        video_save();
        g_ui_dirty = 1;
        return;
    case 8:
        video_cycle_vsync();
        return;
    default:
        return;
    }
}

void video_format_button_label(int row, char *buf, int cap) {
    switch (row) {
    case 0: snprintf(buf, (size_t)cap, "%s", g_fullscreen ? "BORDERLESS FULLSCREEN" : "WINDOWED"); break;
    case 1:
        if (g_custom_w > 0 && g_custom_h > 0 && (g_custom_w != k_res_presets[g_res_idx].w || g_custom_h != k_res_presets[g_res_idx].h))
            snprintf(buf, (size_t)cap, "%s (%dX%d)", k_res_presets[g_res_idx].label, g_custom_w, g_custom_h);
        else
            snprintf(buf, (size_t)cap, "%s", k_res_presets[g_res_idx].label);
        break;
    case 2: {
        static const char *const nm[] = { "AUTO (FILL)", "16:9", "16:10", "21:9", "4:3" };
        snprintf(buf, (size_t)cap, "%s", nm[g_aspect_mode]);
        break;
    }
    case 3: {
        static const char *const qn[] = { "LOW", "MEDIUM", "HIGH", "ULTRA" };
        snprintf(buf, (size_t)cap, "%s", qn[g_quality]);
        break;
    }
    case 4: {
        static const char *const dn[] = { "DEFAULT (1X)", "FAR (2X)", "VERY FAR (4X)", "ULTRA (8X)" };
        snprintf(buf, (size_t)cap, "%s", dn[g_draw_dist]);
        break;
    }
    case 5: snprintf(buf, (size_t)cap, "%dX", k_aniso_levels[g_aniso_idx]); break;
    case 6: {
        static const char *const fn[] = { "DEFAULT", "WIDE (1.15X)", "ULTRA WIDE (1.30X)" };
        snprintf(buf, (size_t)cap, "%s", fn[g_fov_mode]);
        break;
    }
    case 7:
        if (k_fps_limits[g_fps_idx] == 0) snprintf(buf, (size_t)cap, "UNLIMITED");
        else snprintf(buf, (size_t)cap, "%d FPS", k_fps_limits[g_fps_idx]);
        break;
    case 8: snprintf(buf, (size_t)cap, "%s", g_vsync ? "ON" : "OFF"); break;
    default: if (cap > 0) buf[0] = '\0'; break;
    }
}

void video_format_status_line(char *buf, int cap) {
    char fps_s[16];
    if (k_fps_limits[g_fps_idx] == 0) snprintf(fps_s, sizeof(fps_s), "UNLIM");
    else snprintf(fps_s, sizeof(fps_s), "%dFPS", k_fps_limits[g_fps_idx]);
    int msaa = gl_win32_msaa_samples();
    if (msaa >= 2) {
        snprintf(buf, (size_t)cap, "%s %dx%d FBO %dx%d %dXAA %s %dXAF",
                 g_fullscreen ? "FS" : "WIN",
                 res_win_width(), res_win_height(),
                 res_render_height(), res_render_width(),
                 msaa, fps_s, k_aniso_levels[g_aniso_idx]);
    } else {
        snprintf(buf, (size_t)cap, "%s %dx%d FBO %dx%d %s %dXAF",
                 g_fullscreen ? "FS" : "WIN",
                 res_win_width(), res_win_height(),
                 res_render_height(), res_render_width(),
                 fps_s, k_aniso_levels[g_aniso_idx]);
    }
}

float video_get_far_multiplier(void) {
    static const float m[] = { 1.0f, 2.0f, 4.0f, 8.0f };
    return m[g_draw_dist];
}

float video_get_lod_multiplier(void) {
    static const float m[] = { 1.0f, 1.4f, 2.0f, 3.0f };
    return m[g_quality];
}

float video_get_aspect_override(void) {
    switch (g_aspect_mode) {
    case VID_ASPECT_16_9:  return 16.0f / 9.0f;
    case VID_ASPECT_16_10: return 16.0f / 10.0f;
    case VID_ASPECT_21_9:  return 21.0f / 9.0f;
    case VID_ASPECT_4_3:   return 4.0f / 3.0f;
    default: return 0.0f;
    }
}

void video_get_viewport_rect(int win_w, int win_h, int *x_out, int *y_out, int *w_out, int *h_out) {
    float target = video_get_aspect_override();
    if (target <= 0.0f || win_w <= 0 || win_h <= 0) {
        *x_out = 0; *y_out = 0; *w_out = win_w; *h_out = win_h;
        return;
    }
    float win_a = (float)win_w / (float)win_h;
    if (win_a > target) {
        int vw = (int)((float)win_h * target + 0.5f);
        *x_out = (win_w - vw) / 2;
        *y_out = 0;
        *w_out = vw;
        *h_out = win_h;
    } else {
        int vh = (int)((float)win_w / target + 0.5f);
        *x_out = 0;
        *y_out = (win_h - vh) / 2;
        *w_out = win_w;
        *h_out = vh;
    }
}

float video_get_fov_multiplier(void) {
    static const float m[] = { 1.0f, 1.15f, 1.30f };
    return m[g_fov_mode];
}

float video_get_anisotropy_float(void) {
    return (float)k_aniso_levels[g_aniso_idx];
}
