#ifndef ASPHALT6_OBJC_RUNTIME_H
#define ASPHALT6_OBJC_RUNTIME_H

#include "runtime/cpu.h"
#include <stdint.h>

void objc_rt_init(uint8_t *mem);
uint32_t objc_rt_alloc_cfstr(uint8_t *mem, const char *utf8);
const char *objc_rt_cstr(uint8_t *mem, uint32_t str_va);
uint32_t objc_rt_find_class(const char *name);
uint32_t objc_rt_msg_send(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                          uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
int objc_rt_dispatch(Cpu *c, uint8_t *mem, const char *sym);

/* Event hooks from Win32 loop */
void objc_rt_set_script(const char *spec);
void objc_rt_on_touch(int phase, int pointer_id, float x, float y);
void objc_rt_on_key(int vk, int down);
int  objc_rt_key_brake_held(void);

#endif /* ASPHALT6_OBJC_RUNTIME_H */
