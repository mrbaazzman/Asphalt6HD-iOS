#ifndef ASPHALT6_ALLOC_H
#define ASPHALT6_ALLOC_H

#include <stdint.h>

void guest_alloc_init(uint8_t *mem);
uint32_t guest_malloc(uint8_t *mem, uint32_t size);
uint32_t guest_calloc(uint8_t *mem, uint32_t nmemb, uint32_t size);
uint32_t guest_realloc(uint8_t *mem, uint32_t ptr_va, uint32_t size);
void guest_free(uint8_t *mem, uint32_t ptr_va);
uint32_t guest_strdup(uint8_t *mem, const char *s);

#endif /* ASPHALT6_ALLOC_H */
