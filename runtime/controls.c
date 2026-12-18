#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "runtime/controls.h"

#define CTRL_MAX_KEYS 4
#define CTRL_MAX_PAD  2
#define CTRL_ACT_N    ((int)CTRL_ACT_COUNT)

static char g_root_dir[MAX_PATH] = ".";
static int g_loaded = 0;

static uint8_t  g_key_state[256];
static uint8_t  g_key_bind[CTRL_ACT_N][CTRL_MAX_KEYS];
static uint32_t g_pad_bind[CTRL_ACT_N][CTRL_MAX_PAD];
static uint8_t  g_pad_down[CTRL_ACT_N];
static uint8_t  g_pad_active[CTRL_PAD_CODE_MAX];
static uint8_t  g_pad_prev[CTRL_PAD_CODE_MAX];
static uint32_t g_pending_pad_press = 0;
static int      g_have_pending_pad_press = 0;
static char     g_pad_status[64] = "NO CONTROLLER";

static const char *const k_action_names[CTRL_ACT_N] = {
    "THROTTLE",
    "BRAKE",
    "STEER LEFT",
    "STEER RIGHT",
    "NITRO",
    "CAMERA",
    "PAUSE",
};

/* ------------------------- XInput dynamic binding ------------------------- */
typedef struct {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
} PadXInputGamepad;

typedef struct {
    uint32_t dwPacketNumber;
    PadXInputGamepad Gamepad;
} PadXInputState;

typedef uint32_t (WINAPI *PadXInputGetStateFn)(uint32_t, PadXInputState *);

static HMODULE g_xinput_mod = NULL;
static PadXInputGetStateFn g_xinput_get_state = NULL;
static int g_xinput_tried = 0;

static void load_xinput(void) {
    if (g_xinput_tried) return;
    g_xinput_tried = 1;
    static const char *const dlls[] = {
        "xinput1_4.dll", "xinput1_3.dll", "xinput1_2.dll", "xinput1_1.dll", "xinput9_1_0.dll"
    };
    for (int i = 0; i < (int)(sizeof(dlls) / sizeof(dlls[0])) && !g_xinput_get_state; i++) {
        HMODULE h = LoadLibraryA(dlls[i]);
        if (!h) continue;
        PadXInputGetStateFn fn = (PadXInputGetStateFn)(void *)GetProcAddress(h, "XInputGetState");
        if (!fn) fn = (PadXInputGetStateFn)(void *)GetProcAddress(h, (LPCSTR)(uintptr_t)100);
        if (fn) {
            g_xinput_mod = h;
            g_xinput_get_state = fn;
        } else {
            FreeLibrary(h);
        }
    }
}

/* ----------------------------- Defaults / cfg ----------------------------- */
void controls_reset_defaults(void) {
    memset(g_key_bind, 0, sizeof(g_key_bind));
    memset(g_pad_bind, 0, sizeof(g_pad_bind));

    /* Preserve every previous default keyboard binding. */
    g_key_bind[CTRL_ACT_THROTTLE][0] = 'W';
    g_key_bind[CTRL_ACT_THROTTLE][1] = VK_UP;
    g_key_bind[CTRL_ACT_BRAKE][0] = 'S';
    g_key_bind[CTRL_ACT_BRAKE][1] = VK_DOWN;
    g_key_bind[CTRL_ACT_BRAKE][2] = VK_SHIFT;
    g_key_bind[CTRL_ACT_BRAKE][3] = 'B';
    g_key_bind[CTRL_ACT_LEFT][0] = 'A';
    g_key_bind[CTRL_ACT_LEFT][1] = VK_LEFT;
    g_key_bind[CTRL_ACT_RIGHT][0] = 'D';
    g_key_bind[CTRL_ACT_RIGHT][1] = VK_RIGHT;
    g_key_bind[CTRL_ACT_NITRO][0] = VK_SPACE;
    g_key_bind[CTRL_ACT_NITRO][1] = 'N';
    g_key_bind[CTRL_ACT_CAMERA][0] = 'C';
    g_key_bind[CTRL_ACT_PAUSE][0] = VK_ESCAPE;
    g_key_bind[CTRL_ACT_PAUSE][1] = 'P';

    /* Gamepad defaults matching the PC Controls Settings layout. */
    g_pad_bind[CTRL_ACT_THROTTLE][0] = CTRL_PAD_RT;
    g_pad_bind[CTRL_ACT_BRAKE][0] = CTRL_PAD_LT;
    g_pad_bind[CTRL_ACT_LEFT][0] = CTRL_PAD_LS_LEFT;
    g_pad_bind[CTRL_ACT_RIGHT][0] = CTRL_PAD_LS_RIGHT;
    g_pad_bind[CTRL_ACT_NITRO][0] = CTRL_PAD_A;
    g_pad_bind[CTRL_ACT_CAMERA][0] = CTRL_PAD_Y;
    g_pad_bind[CTRL_ACT_PAUSE][0] = CTRL_PAD_START;
}

void controls_set_root(const char *root_dir) {
    if (root_dir && *root_dir) snprintf(g_root_dir, sizeof(g_root_dir), "%s", root_dir);
}

static void controls_cfg_path(char *out, size_t cap, int create_dirs) {
    char ud_dir[MAX_PATH + 32];
    struct stat st;
    snprintf(ud_dir, sizeof(ud_dir), "%s\\build\\userdata", g_root_dir);
    if (stat(ud_dir, &st) == 0) {
        snprintf(out, cap, "%s\\controls.cfg", ud_dir);
        return;
    }
    char b_dir[MAX_PATH + 32];
    snprintf(b_dir, sizeof(b_dir), "%s\\build", g_root_dir);
    if (stat(b_dir, &st) == 0) {
        if (create_dirs) CreateDirectoryA(ud_dir, NULL);
        snprintf(out, cap, "%s\\controls.cfg", ud_dir);
        return;
    }
    snprintf(ud_dir, sizeof(ud_dir), "%s\\userdata", g_root_dir);
    if (create_dirs) CreateDirectoryA(ud_dir, NULL);
    snprintf(out, cap, "%s\\controls.cfg", ud_dir);
}

static int map_cfg_action(int a, int v2) {
    if (v2) return (a >= 0 && a < CTRL_ACT_N) ? a : -1;
    /* v1 had 9 actions (0..5 same, 6 lookback, 7 rewind, 8 pause). */
    if (a >= 0 && a <= 5) return a;
    if (a == 8) return (int)CTRL_ACT_PAUSE;
    return -1;
}

static void controls_load(void) {
    controls_reset_defaults();
    char path[MAX_PATH + 64];
    controls_cfg_path(path, sizeof(path), 0);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    int v2 = 0;
    /* Detect format version first so legacy v1 files migrate cleanly. */
    while (fgets(line, sizeof(line), f)) {
        int ver = 0;
        if (sscanf(line, "version %d", &ver) == 1 && ver >= 2) v2 = 1;
    }
    rewind(f);
    while (fgets(line, sizeof(line), f)) {
        char tag[32];
        if (sscanf(line, "%31s", tag) != 1) continue;
        if (strcmp(tag, "key") == 0) {
            int a = -1, k0 = 0, k1 = 0, k2 = 0, k3 = 0;
            if (sscanf(line, "key %d %d %d %d %d", &a, &k0, &k1, &k2, &k3) == 5) {
                a = map_cfg_action(a, v2);
                if (a >= 0) {
                    int ks[4] = { k0, k1, k2, k3 };
                    memset(g_key_bind[a], 0, sizeof(g_key_bind[a]));
                    for (int i = 0; i < CTRL_MAX_KEYS; i++) {
                        if (ks[i] > 0 && ks[i] < 256) g_key_bind[a][i] = (uint8_t)ks[i];
                    }
                }
            }
        } else if (strcmp(tag, "pad") == 0) {
            int a = -1, p0 = 0, p1 = 0;
            if (sscanf(line, "pad %d %d %d", &a, &p0, &p1) == 3) {
                a = map_cfg_action(a, v2);
                if (a >= 0) {
                    int ps[2] = { p0, p1 };
                    memset(g_pad_bind[a], 0, sizeof(g_pad_bind[a]));
                    for (int i = 0; i < CTRL_MAX_PAD; i++) {
                        if (ps[i] > 0 && ps[i] < CTRL_PAD_CODE_MAX) g_pad_bind[a][i] = (uint32_t)ps[i];
                    }
                }
            }
        }
    }
    fclose(f);
}

void controls_init(void) {
    if (g_loaded) return;
    g_loaded = 1;
    controls_load();
    load_xinput();
}

void controls_save(void) {
    char path[MAX_PATH + 64];
    controls_cfg_path(path, sizeof(path), 1);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "version 2\n# Asphalt 6 PC controls\n");
    for (int a = 0; a < CTRL_ACT_N; a++) {
        fprintf(f, "key %d %d %d %d %d\n", a,
                (int)g_key_bind[a][0], (int)g_key_bind[a][1],
                (int)g_key_bind[a][2], (int)g_key_bind[a][3]);
        fprintf(f, "pad %d %u %u\n", a,
                (unsigned)g_pad_bind[a][0], (unsigned)g_pad_bind[a][1]);
    }
    fclose(f);
}

/* ----------------------------- Binding edits ------------------------------ */
void controls_bind_key(CtrlAction action, int vk) {
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    memset(g_key_bind[action], 0, sizeof(g_key_bind[action]));
    if (vk > 0 && vk < 256) g_key_bind[action][0] = (uint8_t)vk;
}

void controls_clear_key(CtrlAction action) {
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    memset(g_key_bind[action], 0, sizeof(g_key_bind[action]));
}

void controls_bind_pad(CtrlAction action, uint32_t code) {
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    memset(g_pad_bind[action], 0, sizeof(g_pad_bind[action]));
    if (code > 0 && code < CTRL_PAD_CODE_MAX) g_pad_bind[action][0] = code;
}

void controls_clear_pad(CtrlAction action) {
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    memset(g_pad_bind[action], 0, sizeof(g_pad_bind[action]));
}

void controls_capture_reset(void) {
    g_have_pending_pad_press = 0;
    g_pending_pad_press = 0;
}

int controls_take_pad_press(uint32_t *code_out) {
    if (!g_have_pending_pad_press) return 0;
    if (code_out) *code_out = g_pending_pad_press;
    g_have_pending_pad_press = 0;
    g_pending_pad_press = 0;
    return 1;
}

/* ------------------------------ Input state ------------------------------- */
void controls_clear_keys(void) {
    memset(g_key_state, 0, sizeof(g_key_state));
}

void controls_key_event(int vk, int down) {
    if (vk < 0) {
        controls_clear_keys();
        return;
    }
    if (vk >= 0 && vk < 256) g_key_state[vk] = down ? 1 : 0;
}

static int code_is_active(uint32_t code) {
    return code > 0 && code < CTRL_PAD_CODE_MAX && g_pad_active[code];
}

static void add_dpad_from_pov(DWORD pov) {
    if (pov == JOY_POVCENTERED || pov > 31500) return;
    int p = (int)(pov % 36000);
    /* POV values: 0 up, 9000 right, 18000 down, 27000 left. */
    if (p >= 31500 || p <= 4500) g_pad_active[CTRL_PAD_DPAD_UP] = 1;
    if (p >= 4500 && p <= 13500) g_pad_active[CTRL_PAD_DPAD_RIGHT] = 1;
    if (p >= 13500 && p <= 22500) g_pad_active[CTRL_PAD_DPAD_DOWN] = 1;
    if (p >= 22500 && p <= 31500) g_pad_active[CTRL_PAD_DPAD_LEFT] = 1;
}

static void add_generic_axis(int idx, int dir_neg, int dir_pos,
                             int val, int center, int range, int threshold) {
    if (range < 8) return;
    if (threshold < 1) threshold = 1;
    if (val > center + threshold) {
        if (dir_pos > 0 && dir_pos < CTRL_PAD_CODE_MAX) g_pad_active[dir_pos] = 1;
    } else if (val < center - threshold) {
        if (dir_neg > 0 && dir_neg < CTRL_PAD_CODE_MAX) g_pad_active[dir_neg] = 1;
    }
    (void)idx; (void)range;
}

static void add_generic_raw_axis(int axis_idx, int val, int center, int threshold) {
    if (val > center + threshold) {
        int c = CTRL_PAD_GEN_AXIS_BASE + axis_idx * 2;
        if (c < CTRL_PAD_CODE_MAX) g_pad_active[c] = 1;
    } else if (val < center - threshold) {
        int c = CTRL_PAD_GEN_AXIS_BASE + axis_idx * 2 + 1;
        if (c < CTRL_PAD_CODE_MAX) g_pad_active[c] = 1;
    }
}

static void poll_xinput(int *connected_slot) {
    load_xinput();
    if (!g_xinput_get_state) return;
    for (uint32_t slot = 0; slot < 4; slot++) {
        PadXInputState st;
        memset(&st, 0, sizeof(st));
        if (g_xinput_get_state(slot, &st) != 0) continue;
        if (*connected_slot < 0) *connected_slot = (int)slot + 1;
        uint16_t b = st.Gamepad.wButtons;
        if (b & 0x0001u) g_pad_active[CTRL_PAD_DPAD_UP] = 1;
        if (b & 0x0002u) g_pad_active[CTRL_PAD_DPAD_DOWN] = 1;
        if (b & 0x0004u) g_pad_active[CTRL_PAD_DPAD_LEFT] = 1;
        if (b & 0x0008u) g_pad_active[CTRL_PAD_DPAD_RIGHT] = 1;
        if (b & 0x0010u) g_pad_active[CTRL_PAD_START] = 1;
        if (b & 0x0020u) g_pad_active[CTRL_PAD_BACK] = 1;
        if (b & 0x0040u) g_pad_active[CTRL_PAD_L3] = 1;
        if (b & 0x0080u) g_pad_active[CTRL_PAD_R3] = 1;
        if (b & 0x0100u) g_pad_active[CTRL_PAD_LB] = 1;
        if (b & 0x0200u) g_pad_active[CTRL_PAD_RB] = 1;
        if (b & 0x1000u) g_pad_active[CTRL_PAD_A] = 1;
        if (b & 0x2000u) g_pad_active[CTRL_PAD_B] = 1;
        if (b & 0x4000u) g_pad_active[CTRL_PAD_X] = 1;
        if (b & 0x8000u) g_pad_active[CTRL_PAD_Y] = 1;
        if (st.Gamepad.bLeftTrigger > 60) g_pad_active[CTRL_PAD_LT] = 1;
        if (st.Gamepad.bRightTrigger > 60) g_pad_active[CTRL_PAD_RT] = 1;
        const int ax = 15000;
        if (st.Gamepad.sThumbLX > ax) g_pad_active[CTRL_PAD_LS_RIGHT] = 1;
        else if (st.Gamepad.sThumbLX < -ax) g_pad_active[CTRL_PAD_LS_LEFT] = 1;
        if (st.Gamepad.sThumbLY > ax) g_pad_active[CTRL_PAD_LS_UP] = 1;
        else if (st.Gamepad.sThumbLY < -ax) g_pad_active[CTRL_PAD_LS_DOWN] = 1;
        if (st.Gamepad.sThumbRX > ax) g_pad_active[CTRL_PAD_RS_RIGHT] = 1;
        else if (st.Gamepad.sThumbRX < -ax) g_pad_active[CTRL_PAD_RS_LEFT] = 1;
        if (st.Gamepad.sThumbRY > ax) g_pad_active[CTRL_PAD_RS_UP] = 1;
        else if (st.Gamepad.sThumbRY < -ax) g_pad_active[CTRL_PAD_RS_DOWN] = 1;
    }
}

static void poll_generic(int *connected_id) {
    UINT n = joyGetNumDevs();
    if (n > 16) n = 16;
    for (UINT id = 0; id < n; id++) {
        JOYINFOEX ji;
        memset(&ji, 0, sizeof(ji));
        ji.dwSize = sizeof(JOYINFOEX);
        ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(id, &ji) != JOYERR_NOERROR) continue;
        if (*connected_id < 0) *connected_id = (int)id + 1;

        JOYCAPSA caps;
        int have_caps = (joyGetDevCapsA(id, &caps, sizeof(caps)) == JOYERR_NOERROR);

        DWORD buttons = ji.dwButtons;
        if (buttons & (1u << 0)) g_pad_active[CTRL_PAD_A] = 1;
        if (buttons & (1u << 1)) g_pad_active[CTRL_PAD_B] = 1;
        if (buttons & (1u << 2)) g_pad_active[CTRL_PAD_X] = 1;
        if (buttons & (1u << 3)) g_pad_active[CTRL_PAD_Y] = 1;
        if (buttons & (1u << 4)) g_pad_active[CTRL_PAD_LB] = 1;
        if (buttons & (1u << 5)) g_pad_active[CTRL_PAD_RB] = 1;
        if (buttons & (1u << 6)) g_pad_active[CTRL_PAD_BACK] = 1;
        if (buttons & (1u << 7)) g_pad_active[CTRL_PAD_START] = 1;
        if (buttons & (1u << 8)) g_pad_active[CTRL_PAD_L3] = 1;
        if (buttons & (1u << 9)) g_pad_active[CTRL_PAD_R3] = 1;
        for (int b = 10; b < 32; b++) {
            if (buttons & (1u << b)) {
                int c = CTRL_PAD_GEN_BTN_BASE + b;
                if (c < CTRL_PAD_CODE_MAX) g_pad_active[c] = 1;
            }
        }

        int cx = have_caps ? ((int)caps.wXmin + (int)caps.wXmax) / 2 : 32767;
        int cy = have_caps ? ((int)caps.wYmin + (int)caps.wYmax) / 2 : 32767;
        int cr = have_caps ? ((int)caps.wRmin + (int)caps.wRmax) / 2 : 32767;
        int cu = have_caps ? ((int)caps.wUmin + (int)caps.wUmax) / 2 : 32767;
        int cz = have_caps ? ((int)caps.wZmin + (int)caps.wZmax) / 2 : 32767;
        int cv = have_caps ? ((int)caps.wVmin + (int)caps.wVmax) / 2 : 32767;
        int rx = have_caps ? ((int)caps.wXmax - (int)caps.wXmin) / 2 : 32767;
        int ry = have_caps ? ((int)caps.wYmax - (int)caps.wYmin) / 2 : 32767;
        int rr = have_caps ? ((int)caps.wRmax - (int)caps.wRmin) / 2 : 32767;
        int ru = have_caps ? ((int)caps.wUmax - (int)caps.wUmin) / 2 : 32767;
        int rz = have_caps ? ((int)caps.wZmax - (int)caps.wZmin) / 2 : 32767;
        int rv = have_caps ? ((int)caps.wVmax - (int)caps.wVmin) / 2 : 32767;
        if (rx < 1) rx = 32767;
        if (ry < 1) ry = 32767;
        if (rr < 1) rr = 32767;
        if (ru < 1) ru = 32767;
        if (rz < 1) rz = 32767;
        if (rv < 1) rv = 32767;
        add_generic_axis(0, CTRL_PAD_LS_LEFT, CTRL_PAD_LS_RIGHT, (int)ji.dwXpos, cx, rx, (int)(rx * 0.45));
        add_generic_axis(1, CTRL_PAD_LS_UP, CTRL_PAD_LS_DOWN, (int)ji.dwYpos, cy, ry, (int)(ry * 0.45));
        add_generic_raw_axis(0, (int)ji.dwZpos, cz, (int)(rz * 0.45));
        add_generic_raw_axis(1, (int)ji.dwRpos, cr, (int)(rr * 0.45));
        add_generic_raw_axis(2, (int)ji.dwUpos, cu, (int)(ru * 0.45));
        add_generic_raw_axis(3, (int)ji.dwVpos, cv, (int)(rv * 0.45));
        add_dpad_from_pov(ji.dwPOV);
    }
}

void controls_poll(void) {
    if (!g_loaded) controls_init();
    memset(g_pad_active, 0, sizeof(g_pad_active));
    int xslot = -1, gid = -1;
    poll_xinput(&xslot);
    poll_generic(&gid);
    if (xslot > 0) snprintf(g_pad_status, sizeof(g_pad_status), "XINPUT PAD %d", xslot);
    else if (gid > 0) snprintf(g_pad_status, sizeof(g_pad_status), "GENERIC PAD %d", gid);
    else snprintf(g_pad_status, sizeof(g_pad_status), "NO CONTROLLER");

    /* Compute per-action pad state and capture one newly-pressed input. */
    for (int a = 0; a < CTRL_ACT_N; a++) {
        int down = 0;
        for (int s = 0; s < CTRL_MAX_PAD; s++) {
            if (code_is_active(g_pad_bind[a][s])) { down = 1; break; }
        }
        g_pad_down[a] = (uint8_t)down;
    }
    for (int c = 1; c < CTRL_PAD_CODE_MAX; c++) {
        if (g_pad_active[c] && !g_pad_prev[c]) {
            g_pending_pad_press = (uint32_t)c;
            g_have_pending_pad_press = 1;
            break;
        }
    }
    memcpy(g_pad_prev, g_pad_active, sizeof(g_pad_prev));
}

int controls_action_down(CtrlAction action) {
    if (!g_loaded) controls_init();
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return 0;
    for (int i = 0; i < CTRL_MAX_KEYS; i++) {
        int vk = g_key_bind[action][i];
        if (vk > 0 && vk < 256 && g_key_state[vk]) return 1;
    }
    if (g_pad_down[action]) return 1;
    return 0;
}

void controls_pad_connected(char *buf, int cap) {
    if (!g_loaded) controls_init();
    if (buf && cap > 0) snprintf(buf, (size_t)cap, "%s", g_pad_status);
}

/* ------------------------------- Labels ----------------------------------- */
const char *controls_action_name(CtrlAction action) {
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return "";
    return k_action_names[action];
}

void controls_key_name(int vk, char *buf, int cap) {
    if (!buf || cap <= 0) return;
    if (vk <= 0) { snprintf(buf, (size_t)cap, "-"); return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        snprintf(buf, (size_t)cap, "%c", vk);
        return;
    }
    switch (vk) {
    case VK_SPACE:    snprintf(buf, (size_t)cap, "SPACE"); return;
    case VK_LEFT:     snprintf(buf, (size_t)cap, "LEFT"); return;
    case VK_RIGHT:    snprintf(buf, (size_t)cap, "RIGHT"); return;
    case VK_UP:       snprintf(buf, (size_t)cap, "UP"); return;
    case VK_DOWN:     snprintf(buf, (size_t)cap, "DOWN"); return;
    case VK_SHIFT:    snprintf(buf, (size_t)cap, "SHIFT"); return;
    case VK_LSHIFT:   snprintf(buf, (size_t)cap, "LSHIFT"); return;
    case VK_RSHIFT:   snprintf(buf, (size_t)cap, "RSHIFT"); return;
    case VK_CONTROL:  snprintf(buf, (size_t)cap, "CTRL"); return;
    case VK_LCONTROL: snprintf(buf, (size_t)cap, "LCTRL"); return;
    case VK_RCONTROL: snprintf(buf, (size_t)cap, "RCTRL"); return;
    case VK_MENU:     snprintf(buf, (size_t)cap, "ALT"); return;
    case VK_LMENU:    snprintf(buf, (size_t)cap, "LALT"); return;
    case VK_RMENU:    snprintf(buf, (size_t)cap, "RALT"); return;
    case VK_ESCAPE:   snprintf(buf, (size_t)cap, "ESC"); return;
    case VK_RETURN:   snprintf(buf, (size_t)cap, "ENTER"); return;
    case VK_TAB:      snprintf(buf, (size_t)cap, "TAB"); return;
    case VK_BACK:     snprintf(buf, (size_t)cap, "BACKSPACE"); return;
    case VK_DELETE:   snprintf(buf, (size_t)cap, "DELETE"); return;
    case VK_INSERT:   snprintf(buf, (size_t)cap, "INSERT"); return;
    case VK_HOME:     snprintf(buf, (size_t)cap, "HOME"); return;
    case VK_END:      snprintf(buf, (size_t)cap, "END"); return;
    case VK_PRIOR:    snprintf(buf, (size_t)cap, "PGUP"); return;
    case VK_NEXT:     snprintf(buf, (size_t)cap, "PGDN"); return;
    case VK_CAPITAL:  snprintf(buf, (size_t)cap, "CAPS"); return;
    case VK_OEM_MINUS: snprintf(buf, (size_t)cap, "MINUS"); return;
    case VK_OEM_PLUS:  snprintf(buf, (size_t)cap, "PLUS"); return;
    case VK_OEM_COMMA: snprintf(buf, (size_t)cap, "COMMA"); return;
    case VK_OEM_PERIOD:snprintf(buf, (size_t)cap, "PERIOD"); return;
    case VK_OEM_1:    snprintf(buf, (size_t)cap, "SEMI"); return;
    case VK_OEM_2:    snprintf(buf, (size_t)cap, "SLASH"); return;
    case VK_OEM_3:    snprintf(buf, (size_t)cap, "TILDE"); return;
    case VK_OEM_4:    snprintf(buf, (size_t)cap, "LBRACKET"); return;
    case VK_OEM_5:    snprintf(buf, (size_t)cap, "BACKSLASH"); return;
    case VK_OEM_6:    snprintf(buf, (size_t)cap, "RBRACKET"); return;
    case VK_OEM_7:    snprintf(buf, (size_t)cap, "QUOTE"); return;
    default:
        if (vk >= VK_F1 && vk <= VK_F24) {
            snprintf(buf, (size_t)cap, "F%d", vk - VK_F1 + 1);
        } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
            snprintf(buf, (size_t)cap, "NUM%d", vk - VK_NUMPAD0);
        } else {
            snprintf(buf, (size_t)cap, "KEY%02X", vk);
        }
        return;
    }
}

void controls_pad_name(uint32_t code, char *buf, int cap) {
    if (!buf || cap <= 0) return;
    if (code == CTRL_PAD_NONE) { snprintf(buf, (size_t)cap, "-"); return; }
    if (code >= CTRL_PAD_GEN_BTN_BASE && code < CTRL_PAD_GEN_BTN_BASE + 32) {
        snprintf(buf, (size_t)cap, "BTN%u", (unsigned)(code - CTRL_PAD_GEN_BTN_BASE + 1));
        return;
    }
    if (code >= CTRL_PAD_GEN_AXIS_BASE && code < CTRL_PAD_GEN_AXIS_BASE + 8) {
        static const char *const an[4] = { "Z", "R", "U", "V" };
        unsigned rel = (unsigned)(code - CTRL_PAD_GEN_AXIS_BASE);
        snprintf(buf, (size_t)cap, "AXIS %s%s", an[(rel / 2) % 4], (rel & 1) ? "-" : "+");
        return;
    }
    switch (code) {
    case CTRL_PAD_A: snprintf(buf, (size_t)cap, "A"); break;
    case CTRL_PAD_B: snprintf(buf, (size_t)cap, "B"); break;
    case CTRL_PAD_X: snprintf(buf, (size_t)cap, "X"); break;
    case CTRL_PAD_Y: snprintf(buf, (size_t)cap, "Y"); break;
    case CTRL_PAD_LB: snprintf(buf, (size_t)cap, "LB"); break;
    case CTRL_PAD_RB: snprintf(buf, (size_t)cap, "RB"); break;
    case CTRL_PAD_LT: snprintf(buf, (size_t)cap, "LT"); break;
    case CTRL_PAD_RT: snprintf(buf, (size_t)cap, "RT"); break;
    case CTRL_PAD_BACK: snprintf(buf, (size_t)cap, "BACK"); break;
    case CTRL_PAD_START: snprintf(buf, (size_t)cap, "START"); break;
    case CTRL_PAD_L3: snprintf(buf, (size_t)cap, "L3"); break;
    case CTRL_PAD_R3: snprintf(buf, (size_t)cap, "R3"); break;
    case CTRL_PAD_DPAD_UP: snprintf(buf, (size_t)cap, "DPAD UP"); break;
    case CTRL_PAD_DPAD_DOWN: snprintf(buf, (size_t)cap, "DPAD DOWN"); break;
    case CTRL_PAD_DPAD_LEFT: snprintf(buf, (size_t)cap, "DPAD LEFT"); break;
    case CTRL_PAD_DPAD_RIGHT: snprintf(buf, (size_t)cap, "DPAD RIGHT"); break;
    case CTRL_PAD_LS_UP: snprintf(buf, (size_t)cap, "LS UP"); break;
    case CTRL_PAD_LS_DOWN: snprintf(buf, (size_t)cap, "LS DOWN"); break;
    case CTRL_PAD_LS_LEFT: snprintf(buf, (size_t)cap, "LS LEFT"); break;
    case CTRL_PAD_LS_RIGHT: snprintf(buf, (size_t)cap, "LS RIGHT"); break;
    case CTRL_PAD_RS_UP: snprintf(buf, (size_t)cap, "RS UP"); break;
    case CTRL_PAD_RS_DOWN: snprintf(buf, (size_t)cap, "RS DOWN"); break;
    case CTRL_PAD_RS_LEFT: snprintf(buf, (size_t)cap, "RS LEFT"); break;
    case CTRL_PAD_RS_RIGHT: snprintf(buf, (size_t)cap, "RS RIGHT"); break;
    default: snprintf(buf, (size_t)cap, "PAD%u", (unsigned)code); break;
    }
}

void controls_format_keyboard(CtrlAction action, char *buf, int cap) {
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    int any = 0;
    for (int i = 0; i < CTRL_MAX_KEYS; i++) {
        int vk = g_key_bind[action][i];
        if (!vk) continue;
        char nm[24];
        controls_key_name(vk, nm, sizeof(nm));
        if (any) {
            size_t l = strlen(buf);
            snprintf(buf + l, (size_t)(cap > (int)l ? cap - (int)l : 0), " + %s", nm);
        } else {
            snprintf(buf, (size_t)cap, "%s", nm);
        }
        any = 1;
    }
    if (!any) snprintf(buf, (size_t)cap, "-");
}

void controls_format_pad(CtrlAction action, char *buf, int cap) {
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if ((int)action < 0 || (int)action >= CTRL_ACT_N) return;
    int any = 0;
    for (int i = 0; i < CTRL_MAX_PAD; i++) {
        uint32_t code = g_pad_bind[action][i];
        if (!code) continue;
        char nm[24];
        controls_pad_name(code, nm, sizeof(nm));
        if (any) {
            size_t l = strlen(buf);
            snprintf(buf + l, (size_t)(cap > (int)l ? cap - (int)l : 0), " + %s", nm);
        } else {
            snprintf(buf, (size_t)cap, "%s", nm);
        }
        any = 1;
    }
    if (!any) snprintf(buf, (size_t)cap, "-");
}
