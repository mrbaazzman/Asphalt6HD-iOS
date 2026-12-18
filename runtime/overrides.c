#define _CRT_SECURE_NO_WARNINGS
#include "runtime/overrides.h"
#include "runtime/cpu.h"
#include "runtime/mem.h"
#include "runtime/gl_win32.h"
#include "runtime/objc_runtime.h"
#include "runtime/pc_ui.h"
#include "runtime/video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Asphalt 6 HD runtime graphics overrides (verified addresses in armv7 slice):
 *   - DeviceConfig::GetDeviceFactorLOD  @ 0x00228a34
 *   - TrackManager::GetGameplayFarClip @ 0x000f4318
 *   - NativeGetCameraSettings         @ 0x001705f8 (Flash Video/Visuals page init)
 *   - NativeBackFromOption            @ 0x0016dbec (leaves Options menu to main menu)
 * Increase far clip / LOD detail distance for crisp PC widescreen draw distance. */
#define FN_GET_DEVICE_FACTOR_LOD      0x00228a34u
#define FN_GET_GAMEPLAY_FAR_CLIP      0x000f4318u
#define FN_ANIM_CULL_DIST             0x001f48e8u /* AnimatedSceneObject::SceneObjGetCullingDistance */
#define FN_BREAK_CULL_DIST            0x0022acc0u /* BreakableObject::SceneObjGetCullingDistance */
#define FN_NATIVE_GET_CAMERA_SETTINGS 0x001705f8u
#define FN_NATIVE_BACK_FROM_OPTION    0x0016dbecu
#define FN_GP_OPTION_EXECUTE_INIT     0x001b35a8u
#define FN_GP_RACE_NORMAL_UPDATE      0x001b7500u

static recomp_fn_t orig_get_device_factor_lod = NULL;
static recomp_fn_t orig_get_gameplay_far_clip = NULL;
static recomp_fn_t orig_anim_cull_dist = NULL;
static recomp_fn_t orig_break_cull_dist = NULL;
static recomp_fn_t orig_get_camera_settings = NULL;
static recomp_fn_t orig_back_from_option = NULL;
static recomp_fn_t orig_gp_option_init = NULL;
static recomp_fn_t orig_race_normal_update = NULL;
static recomp_fn_t orig_gs_race_state_update = NULL;
static int g_kb_brake_asserted = 0;
static uint8_t *g_ov_mem = NULL;
static uint32_t g_gs_race = 0;
static uint32_t g_gs_race_frame = 0;
static uint32_t g_gp_race_normal = 0;
static uint32_t g_gp_race_normal_frame = 0;
static int g_last_pause_open = 0;

/* GetCameraSettings is also called while the options SWF pre-populates its
 * hidden video component (before GP_Option::ExecuteGPInit) and from other
 * screens during race loading. Only treat it as the Visuals page being shown
 * while the Options menu is active. */
static int g_in_options_menu = 0;

static float bits_to_f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f_to_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void hook_get_device_factor_lod(Cpu *c, uint8_t *mem) {
    if (orig_get_device_factor_lod) orig_get_device_factor_lod(c, mem);
    /* Quality drives LOD detail: LOW 0.40, MEDIUM 0.20, HIGH 0.10, ULTRA 0.05 */
    static const float qlod[] = { 0.40f, 0.20f, 0.10f, 0.05f };
    int q = video_get_quality();
    if (q < 0 || q >= 4) q = 3;
    float want = qlod[q];
    const char *e = getenv("ASPHALT6_LOD_FACTOR");
    if (e && *e) want = (float)atof(e);
    if (want < 0.05f) want = 0.05f;
    if (want > 1.0f) want = 1.0f;
    c->r0 = f_to_bits(want);
}

static void hook_get_gameplay_far_clip(Cpu *c, uint8_t *mem) {
    if (orig_get_gameplay_far_clip) orig_get_gameplay_far_clip(c, mem);
    float base = bits_to_f(c->r0);
    float mult = video_get_far_multiplier();
    const char *e = getenv("ASPHALT6_FAR_MULT");
    if (e && *e) mult = (float)atof(e);
    if (mult < 1.0f) mult = 1.0f;
    float v = base;
    /* The game already uses a large default far clip for some tracks (100000);
     * only scale smaller track-specific far clips, capping at the original ceiling. */
    if (base > 0.0f && base < 50000.0f) {
        v = base * mult;
        if (v > 100000.0f) v = 100000.0f;
        if (v < 500.0f) v = 500.0f;
    }
    c->r0 = f_to_bits(v);
}

static void hook_scene_cull_dist(Cpu *c, uint8_t *mem, recomp_fn_t orig) {
    if (orig) orig(c, mem);
    /* Engine stores squared culling distance; multiply by mult^2 for a mult-times
     * larger object visibility radius. */
    float base_sq = bits_to_f(c->r0);
    float mult = video_get_far_multiplier();
    const char *e = getenv("ASPHALT6_CULL_MULT");
    if (e && *e) mult = (float)atof(e);
    if (mult < 1.0f) mult = 1.0f;
    if (mult > 16.0f) mult = 16.0f;
    float v = base_sq * mult * mult;
    if (v > 1.0e12f) v = 1.0e12f;
    c->r0 = f_to_bits(v);
}

static void hook_anim_cull_dist(Cpu *c, uint8_t *mem) {
    hook_scene_cull_dist(c, mem, orig_anim_cull_dist);
}

static void hook_break_cull_dist(Cpu *c, uint8_t *mem) {
    hook_scene_cull_dist(c, mem, orig_break_cull_dist);
}

/* The game's Flash options SWF calls this native callback when populating the
 * VISUALS/VIDEO page (camera selector, mini-map, speed unit). Use it to show the
 * in-game GRAPHICS SETTINGS button only while that page is on screen. */
static void hook_gp_option_init(Cpu *c, uint8_t *mem) {
    if (orig_gp_option_init) orig_gp_option_init(c, mem);
    g_in_options_menu = 1;
    pc_ui_options_enter_main();
    if (getenv("FF_MENU_LOG")) {
        fprintf(stderr, "[MENU] GP_Option init -> options active, pages hidden (frame %u)\n",
                (unsigned)gl_win32_frame_count());
        fflush(stderr);
    }
}

static void hook_get_camera_settings(Cpu *c, uint8_t *mem) {
    if (orig_get_camera_settings) orig_get_camera_settings(c, mem);
    int video_page_shown = g_in_options_menu;
    if (getenv("FF_MENU_LOG")) {
        fprintf(stderr, "[MENU] GetCameraSettings -> video page %s (frame %u)\n",
                video_page_shown ? "SHOWN" : "hidden",
                (unsigned)gl_win32_frame_count());
        fflush(stderr);
    }
    if (video_page_shown) pc_ui_set_video_menu_active(1);
}

static void hook_back_from_option(Cpu *c, uint8_t *mem) {
    if (getenv("FF_MENU_LOG")) {
        fprintf(stderr, "[MENU] NativeBackFromOption -> leaving options (frame %u)\n",
                (unsigned)gl_win32_frame_count());
        fflush(stderr);
    }
    g_in_options_menu = 0;
    pc_ui_options_leave();
    if (orig_back_from_option) orig_back_from_option(c, mem);
}

/* Authentic race brake-button bridge:
 * GP_RaceNormal mirrors the on-screen HUD brake button state at this+0x38.
 * HandleBreak() copies that into this+0x04 and forwards GamePadEvt(2), and
 * HandleNitroHQ() checks this+0x04 so braking cancels nitro/adrenaline mode.
 * Keyboard brake also goes through GamePadManager directly (for CarControl),
 * but without this mirror GP_RaceNormal never sees the brake and adrenaline
 * would not cancel. Set the same HUD-button field the touch path uses so the
 * game engine's own logic runs unchanged. */
static void hook_race_normal_update(Cpu *c, uint8_t *mem) {
    uint32_t self = c->r0;
    g_ov_mem = mem;
    if (self != 0 && self < GUEST_MEM_SIZE - 0x100u) {
        g_gp_race_normal = self;
        g_gp_race_normal_frame = gl_win32_frame_count();
        uint8_t *brake_field = mem + self + 0x38u;
        int want = objc_rt_key_brake_held();
        if (want) {
            if (!g_kb_brake_asserted) {
                if (*brake_field == 0) {
                    *brake_field = 1;
                    g_kb_brake_asserted = 1;
                }
                /* else: HUD touch is already holding brake; leave it untouched */
            } else if (*brake_field == 0) {
                *brake_field = 1; /* reassert while keyboard brake is held */
            }
        } else if (g_kb_brake_asserted) {
            if (*brake_field != 0) *brake_field = 0;
            g_kb_brake_asserted = 0;
        }
    } else {
        g_kb_brake_asserted = 0;
    }
    if (orig_race_normal_update) orig_race_normal_update(c, mem);
}

static void hook_gs_race_state_update(Cpu *c, uint8_t *mem) {
    g_ov_mem = mem;
    if (c->r0) g_gs_race = c->r0;
    g_gs_race_frame = gl_win32_frame_count();
    if (orig_gs_race_state_update) orig_gs_race_state_update(c, mem);
    if (g_gs_race) {
        int paused = (ld4(mem, g_gs_race + 0x2cu) != 0u);
        if (paused != g_last_pause_open) {
            g_last_pause_open = paused;
            pc_ui_pause_state_changed(paused);
        }
    }
}

int overrides_race_pause_ui_state(void) {
    if (!g_ov_mem || !g_gs_race) return 0;
    uint32_t f = gl_win32_frame_count();
    if (f > g_gs_race_frame + 5u) return 0;
    return (int)ld4(g_ov_mem, g_gs_race + 0x2cu);
}

/* The HUD camera button sets GP_RaceNormal+0x41, which UpdateCameraMode
 * consumes to cycle PlayerProfile cameraUsed 0..2 (near / far / bumper) and
 * apply the matching camera preset. Reuse that exact flag from input. */
int overrides_camera_cycle(void) {
    if (!g_ov_mem || !g_gp_race_normal) return 0;
    uint32_t f = gl_win32_frame_count();
    if (f > g_gp_race_normal_frame + 5u) return 0;
    if (g_gp_race_normal >= GUEST_MEM_SIZE - 0x100u) return 0;
    g_ov_mem[g_gp_race_normal + 0x41u] = 1;
    return 1;
}

/* Keyboard/pad PAUSE action: drive the engine's own GS_Race pause state.
 * Opening invokes GS_Race::PauseToIGM(this, 0) (same path as the HUD pause
 * button). Resuming mirrors the engine's IGM 'Resume' data handler: call
 * GS_Race::SetGamePause(false, true), restore the app/menu flags and clear
 * the IGM sub-state so the next IGMUpdate hides the pause overlay. */
int overrides_race_pause_toggle(void) {
    uint8_t *mem = g_ov_mem;
    if (!mem || !g_gs_race) return 0;
    uint32_t f = gl_win32_frame_count();
    if (f > g_gs_race_frame + 5u) return 0; /* GS_Race::StateUpdate not active recently */
    uint32_t gs = g_gs_race;
    uint32_t state = ld4(mem, gs + 0x2cu);
    if (state == 0u) {
        Cpu tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.sp = 0x1E7FF000u;
        tmp.lr = 0xDEADBEE1u;
        tmp.r0 = gs;
        tmp.r1 = 0u;
        call_target(&tmp, mem, 0x000e9100u); /* GS_Race::PauseToIGM(0) */
        return 1;
    }
    /* Resume from the IGM pause menu. */
    Cpu tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.sp = 0x1E7FF000u;
    tmp.lr = 0xDEADBEE2u;
    tmp.r0 = gs;
    tmp.r1 = 0u; /* false */
    tmp.r2 = 1u; /* true */
    call_target(&tmp, mem, 0x000e8cfcu); /* GS_Race::SetGamePause(false, true) */
    uint32_t app = 0;
    memset(&tmp, 0, sizeof(tmp));
    tmp.sp = 0x1E7FF000u;
    tmp.lr = 0xDEADBEE3u;
    call_target(&tmp, mem, 0x000d8390u); /* Game::GetApp() */
    app = tmp.r0;
    if (app && app < GUEST_MEM_SIZE - 0x30u) mem[app + 0x24u] = 1;
    uint32_t game = ld4(mem, 0x006d373cu);
    if (game && game < GUEST_MEM_SIZE - 0x1b0u) mem[game + 0x1a7u] = 1;
    mem[gs + 0x2cu] = 0;
    mem[gs + 0x2du] = 0;
    mem[gs + 0x2eu] = 0;
    mem[gs + 0x2fu] = 0;
    uint32_t btn = ld4(mem, gs + 0x5cu);
    if (btn && btn < GUEST_MEM_SIZE - 0xa0u) mem[btn + 0x9bu] = 1;
    return 1;
}

void overrides_apply_graphics_settings(uint8_t *mem) {
    (void)mem;
}

void overrides_init(uint8_t *mem) {
    (void)mem;
    dispatch_hook_fn(FN_GET_DEVICE_FACTOR_LOD, hook_get_device_factor_lod, &orig_get_device_factor_lod);
    dispatch_hook_fn(FN_GET_GAMEPLAY_FAR_CLIP, hook_get_gameplay_far_clip, &orig_get_gameplay_far_clip);
    dispatch_hook_fn(FN_ANIM_CULL_DIST, hook_anim_cull_dist, &orig_anim_cull_dist);
    dispatch_hook_fn(FN_BREAK_CULL_DIST, hook_break_cull_dist, &orig_break_cull_dist);
    dispatch_hook_fn(FN_NATIVE_GET_CAMERA_SETTINGS, hook_get_camera_settings, &orig_get_camera_settings);
    dispatch_hook_fn(FN_NATIVE_BACK_FROM_OPTION, hook_back_from_option, &orig_back_from_option);
    dispatch_hook_fn(FN_GP_OPTION_EXECUTE_INIT, hook_gp_option_init, &orig_gp_option_init);
    dispatch_hook_fn(FN_GP_RACE_NORMAL_UPDATE, hook_race_normal_update, &orig_race_normal_update);
    dispatch_hook_fn(0x000ee6f4u, hook_gs_race_state_update, &orig_gs_race_state_update);
}

