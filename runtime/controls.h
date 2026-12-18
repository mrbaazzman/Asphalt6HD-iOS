#ifndef ASPHALT6_CONTROLS_H
#define ASPHALT6_CONTROLS_H

#include <stdint.h>

typedef enum {
    CTRL_ACT_THROTTLE = 0,
    CTRL_ACT_BRAKE,
    CTRL_ACT_LEFT,
    CTRL_ACT_RIGHT,
    CTRL_ACT_NITRO,
    CTRL_ACT_CAMERA,
    CTRL_ACT_PAUSE,
    CTRL_ACT_COUNT
} CtrlAction;

/* Canonical controller inputs. Both XInput pads and generic joysticks map
 * into this namespace; generic-only buttons/axes have stable raw codes. */
enum {
    CTRL_PAD_NONE = 0,
    CTRL_PAD_A = 1,
    CTRL_PAD_B,
    CTRL_PAD_X,
    CTRL_PAD_Y,
    CTRL_PAD_LB,
    CTRL_PAD_RB,
    CTRL_PAD_LT,
    CTRL_PAD_RT,
    CTRL_PAD_BACK,
    CTRL_PAD_START,
    CTRL_PAD_L3,
    CTRL_PAD_R3,
    CTRL_PAD_DPAD_UP,
    CTRL_PAD_DPAD_DOWN,
    CTRL_PAD_DPAD_LEFT,
    CTRL_PAD_DPAD_RIGHT,
    CTRL_PAD_LS_UP,
    CTRL_PAD_LS_DOWN,
    CTRL_PAD_LS_LEFT,
    CTRL_PAD_LS_RIGHT,
    CTRL_PAD_RS_UP,
    CTRL_PAD_RS_DOWN,
    CTRL_PAD_RS_LEFT,
    CTRL_PAD_RS_RIGHT,
    CTRL_PAD_GEN_BTN_BASE = 64,   /* 64..95: raw generic buttons 0..31 */
    CTRL_PAD_GEN_AXIS_BASE = 96,  /* 96..107: generic Z/R/U/V axis directions */
    CTRL_PAD_CODE_MAX = 128
};

void controls_set_root(const char *root_dir);
void controls_init(void);
void controls_save(void);
void controls_reset_defaults(void);

/* Keyboard event state (events come from the Win32 window/script input). */
void controls_key_event(int vk, int down);
void controls_clear_keys(void);

/* Poll XInput + generic joystick state. Call once per pump/frame tick. */
void controls_poll(void);
int  controls_action_down(CtrlAction action);

/* Rebinding helpers and labels for the PC CONTROLS SETTINGS panel. */
void controls_bind_key(CtrlAction action, int vk);
void controls_clear_key(CtrlAction action);
void controls_bind_pad(CtrlAction action, uint32_t code);
void controls_clear_pad(CtrlAction action);
void controls_capture_reset(void);
int  controls_take_pad_press(uint32_t *code_out);
void controls_pad_connected(char *buf, int cap);

const char *controls_action_name(CtrlAction action);
void controls_key_name(int vk, char *buf, int cap);
void controls_pad_name(uint32_t code, char *buf, int cap);
void controls_format_keyboard(CtrlAction action, char *buf, int cap);
void controls_format_pad(CtrlAction action, char *buf, int cap);

#endif /* ASPHALT6_CONTROLS_H */
