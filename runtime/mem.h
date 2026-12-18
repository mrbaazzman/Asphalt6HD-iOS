#ifndef ASPHALT6_MEM_H
#define ASPHALT6_MEM_H

#include <stdint.h>
#include <string.h>

/* Guest virtual address space size: 512 MiB (Mach-O sits at 0x00001000..0x0074a000) */
#define GUEST_MEM_SIZE (512u * 1024u * 1024u)

static inline uint8_t ld1(const uint8_t *mem, uint32_t addr) {
    return mem[addr];
}

static inline uint16_t ld2(const uint8_t *mem, uint32_t addr) {
    uint16_t v;
    memcpy(&v, mem + addr, sizeof(v));
    return v;
}

static inline uint32_t ld4(const uint8_t *mem, uint32_t addr) {
    uint32_t v;
    memcpy(&v, mem + addr, sizeof(v));
    return v;
}

static inline uint64_t ld8(const uint8_t *mem, uint32_t addr) {
    uint64_t v;
    memcpy(&v, mem + addr, sizeof(v));
    return v;
}

static inline void st1(uint8_t *mem, uint32_t addr, uint8_t v) {
    mem[addr] = v;
}

static inline void st2(uint8_t *mem, uint32_t addr, uint16_t v) {
    memcpy(mem + addr, &v, sizeof(v));
}

static inline void st4(uint8_t *mem, uint32_t addr, uint32_t v) {
    memcpy(mem + addr, &v, sizeof(v));
}

static inline void st8(uint8_t *mem, uint32_t addr, uint64_t v) {
    memcpy(mem + addr, &v, sizeof(v));
}

#endif /* ASPHALT6_MEM_H */
