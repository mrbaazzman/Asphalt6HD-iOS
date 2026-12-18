#ifndef ASPHALT6_PC_UI_H
#define ASPHALT6_PC_UI_H

#include <stdint.h>

void pc_ui_open(void);
void pc_ui_close(void);
void pc_ui_toggle(void);
int  pc_ui_is_open(void);

/* In-game VIDEO screen integration: shows a native-styled GRAPHICS SETTINGS
 * button while the game's Visuals/Video options page is active, and opens a
 * full PC graphics settings panel when tapped/clicked. */
void pc_ui_set_video_menu_active(int active);
int  pc_ui_video_menu_active(void);
void pc_ui_set_controls_menu_active(int active);
int  pc_ui_controls_menu_active(void);
void pc_ui_options_enter_main(void);
void pc_ui_options_leave(void);
void pc_ui_pause_state_changed(int open);
int  pc_ui_graphics_is_open(void);
void pc_ui_close_graphics(void);
int  pc_ui_controls_is_open(void);
void pc_ui_close_controls(void);

/* Host input interceptors while overlay is open. Return 1 if consumed. */
int  pc_ui_handle_mouse(int action, int button, int host_x, int host_y);
int  pc_ui_handle_key(uint16_t vk, int is_down);

/* Render overlay on top of default FBO 0 right before swap. */
void pc_ui_render(void);

#endif /* ASPHALT6_PC_UI_H */
