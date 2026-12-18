#include "runtime/alloc.h"
#include "runtime/mem.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define HEAP_START 0x01000000u
#define HEAP_END   0x1E000000u
#define BLOCK_MAGIC 0x4646424Cu /* 'FFBL' */
#define HDR_SIZE 16u

typedef struct {
    uint32_t magic;
    uint32_t size; /* payload size, aligned to 16 */
    uint32_t used;
    uint32_t next_va; /* singly-linked physical order list (0 if last) */
} GuestBlockHdr;

static CRITICAL_SECTION g_heap_cs;
static uint32_t g_heap_top = HEAP_START;
static int g_heap_inited = 0;

/* Segregated free lists by size class for O(1) fast malloc/free */
#define NUM_BINS 24
static uint32_t g_bins[NUM_BINS];

static int size_to_bin(uint32_t sz) {
    int b = 0;
    uint32_t s = 16u;
    while (b < NUM_BINS - 1 && s < sz) {
        s <<= 1;
        b++;
    }
    return b;
}

static int heap_node_ok(uint8_t *mem, uint32_t cur) {
    if (cur < HEAP_START || cur + HDR_SIZE > HEAP_END || (cur & 15u) != 0u) return 0;
    if (ld4(mem, cur) != BLOCK_MAGIC) return 0;
    if (ld4(mem, cur + 8) != 0u) return 0;
    uint32_t nxt = ld4(mem, cur + 12);
    if (nxt != 0u && (nxt < HEAP_START || nxt + HDR_SIZE > HEAP_END || (nxt & 15u) != 0u)) return 0;
    return 1;
}

static void heap_report_corrupt(uint8_t *mem, const char *where, int bin, uint32_t prev, uint32_t cur) {
    uint32_t magic = 0, bsz = 0, used = 0, nxt = 0;
    if (cur >= HEAP_START && cur + 16u <= HEAP_END) {
        magic = ld4(mem, cur); bsz = ld4(mem, cur + 4u);
        used = ld4(mem, cur + 8u); nxt = ld4(mem, cur + 12u);
    }
    fprintf(stderr, "[HEAP] corrupt node in %s bin=%d prev=%08x cur=%08x magic=%08x size=%08x used=%08x next=%08x heap_top=%08x\n",
            where, bin, prev, cur, magic, bsz, used, nxt, g_heap_top);
    /* find physical predecessor/successor blocks in the bump region */
    uint32_t p = HEAP_START;
    while (p + HDR_SIZE <= g_heap_top) {
        uint32_t m = ld4(mem, p), s = ld4(mem, p + 4u), u = ld4(mem, p + 8u), n = ld4(mem, p + 12u);
        if (p + HDR_SIZE + s >= cur && p <= cur + 0x40u) {
            fprintf(stderr, "[HEAP]   nearby blk=%08x payload=%08x magic=%08x size=%08x used=%08x next=%08x\n",
                    p, p + HDR_SIZE, m, s, u, n);
        }
        if (s == 0u) break;
        p += HDR_SIZE + s;
    }
    fflush(stderr);
}

void guest_alloc_init(uint8_t *mem) {
    (void)mem;
    if (g_heap_inited) return;
    InitializeCriticalSection(&g_heap_cs);
    g_heap_top = HEAP_START;
    memset(g_bins, 0, sizeof(g_bins));
    g_heap_inited = 1;
}

uint32_t guest_malloc(uint8_t *mem, uint32_t size) {
    if (!g_heap_inited) guest_alloc_init(mem);
    if (size == 0) size = 16u;
    uint32_t req = (size + 15u) & ~15u;
    int bin = size_to_bin(req);

    EnterCriticalSection(&g_heap_cs);
    /* First try free bins >= bin */
    for (int b = bin; b < NUM_BINS; b++) {
        uint32_t prev = 0;
        uint32_t cur = g_bins[b];
        int steps = 0;
        while (cur && steps < 64) {
            if (!heap_node_ok(mem, cur)) {
                heap_report_corrupt(mem, "alloc", b, prev, cur);
                if (prev) st4(mem, prev + 12, 0u); else g_bins[b] = 0u;
                break;
            }
            uint32_t bsz = ld4(mem, cur + 4);
            uint32_t nxt = ld4(mem, cur + 12);
            if (bsz >= req) {
                if (prev) st4(mem, prev + 12, nxt);
                else g_bins[b] = nxt;
                st4(mem, cur + 8, 1u);
                st4(mem, cur + 12, 0u);
                LeaveCriticalSection(&g_heap_cs);
                return cur + HDR_SIZE;
            }
            prev = cur;
            cur = nxt;
            steps++;
        }
    }

    if (g_heap_top + HDR_SIZE + req > HEAP_END) {
        LeaveCriticalSection(&g_heap_cs);
        fprintf(stderr, "FATAL: guest OOM allocating %u bytes (top=0x%08x)\n", req, g_heap_top);
        return 0;
    }
    uint32_t blk = g_heap_top;
    g_heap_top += HDR_SIZE + req;
    st4(mem, blk + 0, BLOCK_MAGIC);
    st4(mem, blk + 4, req);
    st4(mem, blk + 8, 1u);
    st4(mem, blk + 12, 0u);
    LeaveCriticalSection(&g_heap_cs);
    return blk + HDR_SIZE;
}

uint32_t guest_calloc(uint8_t *mem, uint32_t nmemb, uint32_t size) {
    uint64_t tot = (uint64_t)nmemb * (uint64_t)size;
    if (tot > 0x10000000ULL) return 0;
    uint32_t p = guest_malloc(mem, (uint32_t)tot);
    if (p && tot > 0) memset(mem + p, 0, (size_t)tot);
    return p;
}

void guest_free(uint8_t *mem, uint32_t ptr_va) {
    if (ptr_va < HEAP_START + HDR_SIZE || ptr_va >= HEAP_END) return;
    uint32_t blk = ptr_va - HDR_SIZE;
    if ((ptr_va & 15u) != 0u) return;
    if (ld4(mem, blk + 0) != BLOCK_MAGIC) return;

    EnterCriticalSection(&g_heap_cs);
    if (ld4(mem, blk + 8) == 0u) {
        LeaveCriticalSection(&g_heap_cs);
        return; /* ignore double-free safely */
    }
    uint32_t bsz = ld4(mem, blk + 4);
    int bin = size_to_bin(bsz);
    st4(mem, blk + 8, 0u);
    st4(mem, blk + 12, g_bins[bin]);
    g_bins[bin] = blk;
    LeaveCriticalSection(&g_heap_cs);
}

uint32_t guest_realloc(uint8_t *mem, uint32_t ptr_va, uint32_t size) {
    if (ptr_va == 0) return guest_malloc(mem, size);
    if (size == 0) {
        guest_free(mem, ptr_va);
        return 0;
    }
    if (ptr_va < HEAP_START + HDR_SIZE || ptr_va >= HEAP_END) return guest_malloc(mem, size);
    uint32_t blk = ptr_va - HDR_SIZE;
    if (ld4(mem, blk + 0) != BLOCK_MAGIC) return guest_malloc(mem, size);
    uint32_t old_sz = ld4(mem, blk + 4);
    if (old_sz >= size) return ptr_va;
    uint32_t np = guest_malloc(mem, size);
    if (!np) return 0;
    memcpy(mem + np, mem + ptr_va, old_sz < size ? old_sz : size);
    guest_free(mem, ptr_va);
    return np;
}

uint32_t guest_strdup(uint8_t *mem, const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    uint32_t p = guest_malloc(mem, (uint32_t)n);
    if (p) memcpy(mem + p, s, n);
    return p;
}
