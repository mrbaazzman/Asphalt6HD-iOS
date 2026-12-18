#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "runtime/cpu.h"
#include "runtime/mem.h"
#include "build/gen/guest_imports.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct { uint32_t kind; uint32_t target; uint32_t lr; uint32_t r0; uint32_t sp; } TraceEntry;
typedef struct { TraceEntry entries[32]; uint32_t pos; } TraceBuf;
static DWORD g_trace_tls = TLS_OUT_OF_INDEXES;
static int g_trace_live = 0;

#define TEXT_BASE 0x00002440u
#define TEXT_END  0x0063d0a4u
#define STUB_BASE 0x0063d0a4u
#define STUB_END  0x0063e9c4u
#define FN_LUT_SIZE ((TEXT_END - TEXT_BASE) >> 1)
#define STUB_LUT_SIZE ((STUB_END - STUB_BASE) / 12u)

typedef struct { uint32_t va; recomp_fn_t fn; } RecompFnEntry;
typedef struct { uint32_t stub_va; uint32_t target_va; uint8_t kind; const char *sym; const char *dylib; } RecompStubEntry;

extern const RecompFnEntry g_recomp_fns[];
extern const uint32_t g_recomp_fn_count;
extern const RecompStubEntry g_recomp_stubs[];
extern const uint32_t g_recomp_stub_count;

void imports_dispatch(Cpu *c, uint8_t *mem, const RecompStubEntry *stub);
void imports_dispatch_sentinel(Cpu *c, uint8_t *mem, uint32_t sentinel_va, const char *name);

static recomp_fn_t *g_fn_lut = NULL;
static const RecompStubEntry *g_stub_lut[STUB_LUT_SIZE];
static int g_dispatch_ready = 0;

void dispatch_init(void) {
    if (g_dispatch_ready) return;
    if (!g_fn_lut) {
        g_fn_lut = (recomp_fn_t *)VirtualAlloc(NULL, (size_t)FN_LUT_SIZE * sizeof(recomp_fn_t),
                                               MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_fn_lut) {
            fprintf(stderr, "FATAL: dispatch table allocation failed\n");
            ExitProcess(1);
        }
    }
    if (getenv("FF_TRACE")) g_trace_live = atoi(getenv("FF_TRACE"));
    if (g_trace_tls == TLS_OUT_OF_INDEXES) g_trace_tls = TlsAlloc();
    for (uint32_t i = 0; i < g_recomp_fn_count; i++) {
        uint32_t va = g_recomp_fns[i].va & ~1u;
        if (va >= TEXT_BASE && va < TEXT_END) {
            g_fn_lut[(va - TEXT_BASE) >> 1] = g_recomp_fns[i].fn;
        }
    }
    for (uint32_t i = 0; i < g_recomp_stub_count; i++) {
        uint32_t sva = g_recomp_stubs[i].stub_va;
        if (sva >= STUB_BASE && sva < STUB_END) {
            g_stub_lut[(sva - STUB_BASE) / 12u] = &g_recomp_stubs[i];
        }
    }
    g_dispatch_ready = 1;
}

int dispatch_hook_fn(uint32_t va, recomp_fn_t replacement, recomp_fn_t *out_orig) {
    if (!g_dispatch_ready) dispatch_init();
    va &= ~1u;
    if (va < TEXT_BASE || va >= TEXT_END) return 0;
    uint32_t idx = (va - TEXT_BASE) >> 1;
    if (out_orig) *out_orig = g_fn_lut[idx];
    if (replacement) g_fn_lut[idx] = replacement;
    return 1;
}

const char *dispatch_lookup_stub_name(uint32_t stub_va) {
    if (stub_va >= STUB_BASE && stub_va < STUB_END) {
        const RecompStubEntry *s = g_stub_lut[(stub_va - STUB_BASE) / 12u];
        if (s) return s->sym;
    }
    return NULL;
}

static TraceBuf g_global_trace;
static TraceBuf *get_trace_buf(void) {
    return &g_global_trace;
}

void dispatch_dump_trace(void) {
    TraceBuf *tb = get_trace_buf();
    if (!tb) return;
    fprintf(stderr, "Recent guest call trace (oldest -> newest):\n");
    for (uint32_t k = 0; k < 32; k++) {
        uint32_t i = (tb->pos + k) & 31u;
        TraceEntry *t = &tb->entries[i];
        if (!t->target && !t->lr) continue;
        const char *nm = (t->kind == 2) ? dispatch_lookup_stub_name(t->target) : NULL;
        fprintf(stderr, "  [%2u] kind=%u target=0x%08x (%s) lr=0x%08x r0=0x%08x sp=0x%08x\n",
                k, t->kind, t->target, nm ? nm : "", t->lr, t->r0, t->sp);
    }
    fflush(stderr);
}

static inline void trace_push(uint32_t kind, uint32_t target, const Cpu *c) {
    if (g_trace_live) {
        const char *nm = (kind == 2) ? dispatch_lookup_stub_name(target) : NULL;
        if (g_trace_live >= 2 || kind != 1) {
            fprintf(stderr, "T kind=%u target=0x%08x (%s) lr=0x%08x r0=0x%08x r1=0x%08x sp=0x%08x\n",
                    kind, target, nm ? nm : "", c->lr, c->r0, c->r1, c->sp);
            fflush(stderr);
        }
    }
    TraceBuf *tb = get_trace_buf();
    if (!tb) return;
    TraceEntry *t = &tb->entries[tb->pos & 31u];
    t->kind = kind;
    t->target = target;
    t->lr = c->lr;
    t->r0 = c->r0;
    t->sp = c->sp;
    tb->pos++;
}

void call_import(Cpu *c, uint8_t *mem, uint32_t stub_va) {
    trace_push(2, stub_va, c);
    if (stub_va >= STUB_BASE && stub_va < STUB_END) {
        const RecompStubEntry *s = g_stub_lut[(stub_va - STUB_BASE) / 12u];
        if (s) {
            if (s->kind == 2 && s->target_va != 0) {
                call_target(c, mem, s->target_va);
                return;
            }
            imports_dispatch(c, mem, s);
            return;
        }
    }
    fprintf(stderr, "FATAL: unknown stub_va 0x%08x (lr=0x%08x)\n", stub_va, c->lr);
    dispatch_dump_trace();
    exit(1);
}

static const char *safe_gstr(const uint8_t *mem, uint32_t va) {
    return (va > 0x1000 && va < (GUEST_MEM_SIZE - 16u)) ? (const char *)(mem + va) : "<null>";
}

static void print_logf_msg(const Cpu *c, const uint8_t *mem) {
    const char *fmt = safe_gstr(mem, c->r1);
    uint32_t args[6] = { c->r2, c->r3, 0, 0, 0, 0 };
    if (c->sp > 0x1000 && c->sp < (GUEST_MEM_SIZE - 16u)) {
        for (int i = 0; i < 4; i++) args[2 + i] = *(const uint32_t *)(mem + c->sp + (uint32_t)i * 4u);
    }
    fprintf(stderr, "[ENG_LOGF %u] ", c->r0);
    int ai = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p == '%' && p[1] && ai < 6) {
            p++;
            if (*p == 's') fputs(safe_gstr(mem, args[ai++]), stderr);
            else if (*p == 'd' || *p == 'i') fprintf(stderr, "%d", (int32_t)args[ai++]);
            else if (*p == 'u') fprintf(stderr, "%u", args[ai++]);
            else if (*p == 'x' || *p == 'X') fprintf(stderr, "0x%x", args[ai++]);
            else if (*p == '%') fputc('%', stderr);
            else fprintf(stderr, "%%%c(0x%x)", *p, args[ai++]);
        } else {
            fputc(*p, stderr);
        }
    }
    fputc('\n', stderr);
}

void call_target(Cpu *c, uint8_t *mem, uint32_t target) {
    trace_push(1, target, c);
    uint32_t va = target & ~1u;
    if (va >= TEXT_BASE && va < TEXT_END) {
        recomp_fn_t fn = g_fn_lut[(va - TEXT_BASE) >> 1];
        if (fn) {
            (void)print_logf_msg;
            {
                static int abi_dbg = -1;
                if (abi_dbg < 0) { const char *e = getenv("FF_ABI_CHECK"); abi_dbg = (e && atoi(e) != 0) ? 1 : 0; }
                uint32_t sv4 = c->r4, sv5 = c->r5, sv6 = c->r6, sv7 = c->r7, sv8 = c->r8, sv9 = c->r9, sv10 = c->r10, sv11 = c->r11;
                fn(c, mem);
                if (abi_dbg && (c->r4 != sv4 || c->r5 != sv5 || c->r6 != sv6 || c->r7 != sv7)) {
                    fprintf(stderr, "ABI_CLOBBER target=0x%08x lr=0x%08x r4:%08x->%08x r5:%08x->%08x r6:%08x->%08x r7:%08x->%08x\n",
                            va, c->lr, sv4, c->r4, sv5, c->r5, sv6, c->r6, sv7, c->r7);
                    fflush(stderr);
                }
            }
            return;
        }
    }
    if (va >= STUB_BASE && va < STUB_END) {
        call_import(c, mem, va);
        return;
    }
    fprintf(stderr, "FATAL: unmapped call_target 0x%08x (lr=0x%08x, r0=0x%08x)\n", target, c->lr, c->r0);
    dispatch_dump_trace();
    exit(1);
}

void call_indirect(Cpu *c, uint8_t *mem, uint32_t target) {
    trace_push(3, target, c);
    if (target == 0) {
        fprintf(stderr, "FATAL: NULL indirect call (lr=0x%08x)\n", c->lr);
        dispatch_dump_trace();
        exit(1);
    }
    if ((target & 0xFF000000u) == 0xFE000000u) {
        uint32_t idx = target - 0xFE000001u;
        if (idx < GUEST_SENTINEL_COUNT) {
            imports_dispatch_sentinel(c, mem, target, g_func_sentinels[idx].name);
            return;
        }
        fprintf(stderr, "FATAL: unknown sentinel indirect call 0x%08x (lr=0x%08x)\n", target, c->lr);
        dispatch_dump_trace();
        exit(1);
    }
    call_target(c, mem, target);
}
