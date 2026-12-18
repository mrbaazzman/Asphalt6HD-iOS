#ifndef ASPHALT6_AUDIO_WIN32_H
#define ASPHALT6_AUDIO_WIN32_H

#include "runtime/cpu.h"
#include <stdint.h>

void audio_win32_set_capture(const char *wav_path);
void audio_win32_shutdown(void);
int audio_win32_dispatch(Cpu *c, uint8_t *mem, const char *sym);

#endif /* ASPHALT6_AUDIO_WIN32_H */
