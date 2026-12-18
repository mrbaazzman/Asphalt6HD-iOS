#ifndef ASPHALT6_OVERRIDES_H
#define ASPHALT6_OVERRIDES_H

#include <stdint.h>

/* Install iOS binary hooks (widescreen aspect, FOV, LOD, far clip, UI UV inset). */
void overrides_init(uint8_t *mem);

/* Push current video.c quality/LOD/far-clip settings into guest DeviceConfig globals. */
void overrides_apply_graphics_settings(uint8_t *mem);

/* Pause-menu keyboard/pad action: opens the authentic in-game pause menu
 * (GS_Race::PauseToIGM) or resumes it. Returns 1 if handled. */
int overrides_race_pause_toggle(void);
int overrides_race_pause_ui_state(void);
/* Authentic HUD camera button action: cycles the 3 game camera modes. */
int overrides_camera_cycle(void);

#endif /* ASPHALT6_OVERRIDES_H */
