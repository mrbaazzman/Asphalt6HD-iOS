#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "runtime/cpu.h"
#include "runtime/mem.h"
#include "runtime/alloc.h"
#include "runtime/vfs.h"
#include "runtime/gl_win32.h"
#include "runtime/audio_win32.h"
#include "runtime/objc_runtime.h"
#include "build/gen/guest_imports.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    uint32_t stub_va;
    uint32_t target_va;
    uint8_t kind;
    const char *sym;
    const char *dylib;
} RecompStubEntry;

extern const RecompStubEntry g_recomp_stubs[];
extern const uint32_t g_recomp_stub_count;

static volatile LONG g_once_init = 0;
static CRITICAL_SECTION g_rt_lock;
static CRITICAL_SECTION g_str_lock;
static CRITICAL_SECTION g_cond_cs;
static LARGE_INTEGER g_qpc_freq;
static LARGE_INTEGER g_qpc_start;
static uint32_t g_guest_rand = 1u;

/* Thread-local guest errno table mapped into guest memory [0x1F300000..0x1F300100) */
#define ERRNO_SLOTS 64
#define ERRNO_GUEST_BASE 0x1F300000u
static DWORD g_errno_tids[ERRNO_SLOTS];

static void ensure_init(void) {
    if (InterlockedCompareExchange(&g_once_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_rt_lock);
        InitializeCriticalSection(&g_str_lock);
        InitializeCriticalSection(&g_cond_cs);
        QueryPerformanceFrequency(&g_qpc_freq);
        QueryPerformanceCounter(&g_qpc_start);
        InterlockedExchange(&g_once_init, 2);
    }
    while (InterlockedCompareExchange(&g_once_init, 2, 2) != 2) {
        Sleep(0);
    }
}

static const char *gstr(uint8_t *mem, uint32_t va) {
    return va ? (const char *)(mem + va) : "";
}

static uint32_t errno_guest_ptr(void) {
    ensure_init();
    DWORD tid = GetCurrentThreadId();
    EnterCriticalSection(&g_rt_lock);
    int free_idx = -1;
    for (int i = 0; i < ERRNO_SLOTS; i++) {
        if (g_errno_tids[i] == tid) {
            LeaveCriticalSection(&g_rt_lock);
            return ERRNO_GUEST_BASE + (uint32_t)(i * 4);
        }
        if (g_errno_tids[i] == 0 && free_idx < 0) free_idx = i;
    }
    int slot = (free_idx >= 0) ? free_idx : 0;
    g_errno_tids[slot] = tid;
    LeaveCriticalSection(&g_rt_lock);
    return ERRNO_GUEST_BASE + (uint32_t)(slot * 4);
}

static void set_guest_errno(uint8_t *mem, int err) {
    st4(mem, errno_guest_ptr(), (uint32_t)err);
}

/* =========================================================================
 * ARMv7 APCS SoftFP Register/Stack Arg Readers
 * ========================================================================= */
typedef struct {
    Cpu *c;
    uint8_t *mem;
    int reg_idx;   /* next arg word: 0..3 => r0..r3, >=4 => stack offset (reg_idx-4)*4 */
} ArmVarArg;

static void va_arm_init(ArmVarArg *va, Cpu *c, uint8_t *mem, int first_word_idx) {
    va->c = c;
    va->mem = mem;
    va->reg_idx = first_word_idx;
}

static uint32_t va_arm_read_word(ArmVarArg *va, int idx) {
    if (idx == 0) return va->c->r0;
    if (idx == 1) return va->c->r1;
    if (idx == 2) return va->c->r2;
    if (idx == 3) return va->c->r3;
    return ld4(va->mem, va->c->sp + (uint32_t)((idx - 4) * 4));
}

static uint32_t va_arm_u32(ArmVarArg *va) {
    return va_arm_read_word(va, va->reg_idx++);
}

static uint64_t va_arm_u64(ArmVarArg *va) {
    /* Apple armv7 variadic (base PCS) packs 64-bit args as two consecutive 4-byte
       words with no even-register padding: e.g. snprintf(buf,cap,fmt,double) passes
       the low word in r3 and the high word at [sp].  Matching the guest compiler is
       essential for %.14g formatting in gameswf as_value::to_tu_string. */
    uint32_t lo = va_arm_read_word(va, va->reg_idx++);
    uint32_t hi = va_arm_read_word(va, va->reg_idx++);
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

static uint64_t cpu_ret_f64(Cpu *c, double v) {
    uint64_t b = f64_to_u64(v);
    c->r0 = (uint32_t)b;
    c->r1 = (uint32_t)(b >> 32);
    return b;
}

static double cpu_arg_f64(Cpu *c, int pair_idx) {
    /* pair_idx 0 -> (r0,r1), pair_idx 1 -> (r2,r3) */
    uint64_t lo = (pair_idx == 0) ? c->r0 : c->r2;
    uint64_t hi = (pair_idx == 0) ? c->r1 : c->r3;
    return u64_to_f64(lo | (hi << 32));
}

/* Full printf formatter using ARMv7 softfp varargs or guest va_list pointer */
typedef struct {
    int use_mem_ap;
    ArmVarArg reg_va;
    uint8_t *mem;
    uint32_t ap_guest;
    int word_off;
} FlexVa;

static uint32_t flex_u32(FlexVa *fv) {
    if (!fv->use_mem_ap) return va_arm_u32(&fv->reg_va);
    return ld4(fv->mem, fv->ap_guest + (uint32_t)(fv->word_off++ * 4));
}

static uint64_t flex_u64(FlexVa *fv) {
    if (!fv->use_mem_ap) return va_arm_u64(&fv->reg_va);
    /* Guest va_list on armv7 uses the same packed 4-byte vararg layout. */
    uint32_t addr = fv->ap_guest + (uint32_t)(fv->word_off * 4);
    uint32_t lo = ld4(fv->mem, addr);
    uint32_t hi = ld4(fv->mem, addr + 4u);
    fv->word_off += 2;
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

static int flex_vsnprintf(char *out, size_t cap, const char *fmt, FlexVa *fv, uint8_t *mem) {
    size_t pos = 0;
    const char *p = fmt ? fmt : "";
    while (*p) {
        if (*p != '%') {
            if (out && pos + 1 < cap) out[pos] = *p;
            pos++;
            p++;
            continue;
        }
        const char *spec_start = p++;
        char spec_buf[64];
        size_t sidx = 0;
        spec_buf[sidx++] = '%';

        /* flags */
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0') {
            if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = *p;
            p++;
        }
        /* width */
        int width_val = 0, has_dyn_width = 0;
        if (*p == '*') {
            width_val = (int32_t)flex_u32(fv);
            has_dyn_width = 1;
            if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = '*';
            p++;
        } else {
            while (isdigit((unsigned char)*p)) {
                if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = *p;
                p++;
            }
        }
        /* precision */
        int prec_val = 0, has_dyn_prec = 0;
        if (*p == '.') {
            if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = '.';
            p++;
            if (*p == '*') {
                prec_val = (int32_t)flex_u32(fv);
                has_dyn_prec = 1;
                if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = '*';
                p++;
            } else {
                while (isdigit((unsigned char)*p)) {
                    if (sidx + 1 < sizeof(spec_buf) - 16) spec_buf[sidx++] = *p;
                    p++;
                }
            }
        }
        /* length */
        int is_ll = 0, is_l = 0, is_h = 0, is_hh = 0;
        if (*p == 'l') {
            p++;
            if (*p == 'l') { is_ll = 1; p++; }
            else is_l = 1;
        } else if (*p == 'h') {
            p++;
            if (*p == 'h') { is_hh = 1; p++; }
            else is_h = 1;
        } else if (*p == 'z' || *p == 't' || *p == 'j') {
            if (*p == 'j') is_ll = 1;
            p++;
        }

        char conv = *p ? *p++ : '\0';
        if (conv == '%') {
            if (out && pos + 1 < cap) out[pos] = '%';
            pos++;
            continue;
        }
        if (!conv) {
            for (const char *q = spec_start; q < p; q++) {
                if (out && pos + 1 < cap) out[pos] = *q;
                pos++;
            }
            break;
        }

        char tmp[1024];
        int n = 0;
        if (is_ll) { spec_buf[sidx++] = 'l'; spec_buf[sidx++] = 'l'; }
        else if (is_l && conv != 's' && conv != 'c') { spec_buf[sidx++] = 'l'; }
        else if (is_h) { spec_buf[sidx++] = 'h'; }
        else if (is_hh) { spec_buf[sidx++] = 'h'; spec_buf[sidx++] = 'h'; }
        spec_buf[sidx++] = conv;
        spec_buf[sidx] = '\0';

        if (conv == 'n') {
            uint32_t ptr = flex_u32(fv);
            if (ptr) st4(mem, ptr, (uint32_t)pos);
            continue;
        } else if (conv == 's') {
            uint32_t va_s = flex_u32(fv);
            const char *s = va_s ? (const char *)(mem + va_s) : "(null)";
            /* Rebuild format without 'l' if %ls was passed on ASCII strings, else wide? */
            if (is_l && va_s) {
                /* wchar_t on Darwin ARM is 32-bit UTF-32; narrow ASCII fallback */
                char wbuf[512];
                size_t wi = 0;
                uint32_t addr = va_s;
                while (wi + 1 < sizeof(wbuf)) {
                    uint32_t ch = ld4(mem, addr);
                    if (ch == 0) break;
                    wbuf[wi++] = (char)(ch & 0x7Fu);
                    addr += 4;
                }
                wbuf[wi] = '\0';
                s = wbuf;
                spec_buf[sidx - 1] = 's';
                if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, s);
                else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, s);
                else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, s);
                else n = snprintf(tmp, sizeof(tmp), spec_buf, s);
            } else {
                size_t slen = strlen(s);
                if (slen + 64 < sizeof(tmp)) {
                    if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, s);
                    else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, s);
                    else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, s);
                    else n = snprintf(tmp, sizeof(tmp), spec_buf, s);
                } else {
                    for (size_t k = 0; k < slen; k++) {
                        if (out && pos + 1 < cap) out[pos] = s[k];
                        pos++;
                    }
                    continue;
                }
            }
        } else if (conv == 'c') {
            int chv = (int)flex_u32(fv);
            if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, chv);
            else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, chv);
            else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, chv);
            else n = snprintf(tmp, sizeof(tmp), spec_buf, chv);
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' ||
                   conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') {
            double dv = u64_to_f64(flex_u64(fv));
            if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, dv);
            else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, dv);
            else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, dv);
            else n = snprintf(tmp, sizeof(tmp), spec_buf, dv);
        } else if (conv == 'p') {
            uint32_t pv = flex_u32(fv);
            snprintf(spec_buf, sizeof(spec_buf), "0x%%x");
            n = snprintf(tmp, sizeof(tmp), spec_buf, pv);
        } else if (is_ll) {
            uint64_t v = flex_u64(fv);
            if (conv == 'd' || conv == 'i') {
                int64_t sv = (int64_t)v;
                if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, sv);
                else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, sv);
                else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, sv);
                else n = snprintf(tmp, sizeof(tmp), spec_buf, sv);
            } else {
                if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, v);
                else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, v);
                else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, v);
                else n = snprintf(tmp, sizeof(tmp), spec_buf, v);
            }
        } else {
            uint32_t v = flex_u32(fv);
            if (conv == 'd' || conv == 'i') {
                int32_t sv = is_hh ? (int8_t)v : (is_h ? (int16_t)v : (int32_t)v);
                if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, (int)sv);
                else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, (int)sv);
                else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, (int)sv);
                else n = snprintf(tmp, sizeof(tmp), spec_buf, (int)sv);
            } else {
                uint32_t uv = is_hh ? (uint8_t)v : (is_h ? (uint16_t)v : v);
                if (has_dyn_width && has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, prec_val, (unsigned)uv);
                else if (has_dyn_width) n = snprintf(tmp, sizeof(tmp), spec_buf, width_val, (unsigned)uv);
                else if (has_dyn_prec) n = snprintf(tmp, sizeof(tmp), spec_buf, prec_val, (unsigned)uv);
                else n = snprintf(tmp, sizeof(tmp), spec_buf, (unsigned)uv);
            }
        }

        if (n > 0) {
            size_t copy_n = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
            for (size_t k = 0; k < copy_n; k++) {
                if (out && pos + 1 < cap) out[pos] = tmp[k];
                pos++;
            }
        }
    }
    if (out && cap > 0) {
        size_t term = (pos < cap) ? pos : cap - 1;
        out[term] = '\0';
    }
    return (int)pos;
}

/* =========================================================================
 * Full Sscanf Implementation (%f float vs %lf double, %[], %*, %n, etc.)
 * ========================================================================= */
static int guest_vsscanf(const char *src, const char *fmt, ArmVarArg *va, uint8_t *mem, int *out_consumed) {
    if (!src || !fmt) return EOF;
    const char *s = src;
    const char *f = fmt;
    int assigned = 0;

    while (*f) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*f)) f++;
            while (isspace((unsigned char)*s)) s++;
            continue;
        }
        if (*f != '%') {
            if (*s != *f) goto done;
            s++;
            f++;
            continue;
        }
        f++;
        if (*f == '%') {
            if (*s != '%') goto done;
            s++;
            f++;
            continue;
        }
        int suppress = 0;
        if (*f == '*') { suppress = 1; f++; }

        int width = 0;
        while (isdigit((unsigned char)*f)) {
            width = width * 10 + (*f - '0');
            f++;
        }

        int is_l = 0, is_ll = 0, is_h = 0, is_hh = 0;
        if (*f == 'l') { f++; if (*f == 'l') { is_ll = 1; f++; } else is_l = 1; }
        else if (*f == 'h') { f++; if (*f == 'h') { is_hh = 1; f++; } else is_h = 1; }
        else if (*f == 'z' || *f == 'j' || *f == 't') { f++; }

        char conv = *f++;
        if (!conv) break;

        if (conv == 'n') {
            if (!suppress) {
                uint32_t ptr = va_arm_u32(va);
                if (ptr) st4(mem, ptr, (uint32_t)(s - src));
            }
            continue;
        }

        if (conv == 'c') {
            int cnt = (width > 0) ? width : 1;
            if (!*s) { assigned = assigned ? assigned : EOF; goto done; }
            uint32_t dst = suppress ? 0 : va_arm_u32(va);
            for (int k = 0; k < cnt; k++) {
                if (!*s) { assigned = assigned ? assigned : EOF; goto done; }
                if (!suppress && dst) st1(mem, dst + (uint32_t)k, (uint8_t)*s);
                s++;
            }
            if (!suppress) assigned++;
            continue;
        }

        if (conv == '[') {
            int invert = 0;
            uint8_t table[256] = {0};
            if (*f == '^') { invert = 1; f++; }
            if (*f == ']') { table[(unsigned char)']'] = 1; f++; }
            while (*f && *f != ']') {
                if (f[1] == '-' && f[2] && f[2] != ']') {
                    unsigned char a = (unsigned char)f[0], b = (unsigned char)f[2];
                    for (unsigned c2 = a; c2 <= b; c2++) table[c2] = 1;
                    f += 3;
                } else {
                    table[(unsigned char)*f] = 1;
                    f++;
                }
            }
            if (*f == ']') f++;
            uint32_t dst = suppress ? 0 : va_arm_u32(va);
            int maxc = (width > 0) ? width : 0x7FFFFFFF;
            int n = 0;
            while (*s && n < maxc) {
                int match = table[(unsigned char)*s] ^ invert;
                if (!match) break;
                if (!suppress && dst) st1(mem, dst + (uint32_t)n, (uint8_t)*s);
                s++;
                n++;
            }
            if (n == 0) { assigned = assigned ? assigned : (*s ? assigned : EOF); goto done; }
            if (!suppress && dst) st1(mem, dst + (uint32_t)n, 0);
            if (!suppress) assigned++;
            continue;
        }

        while (isspace((unsigned char)*s)) s++;
        if (!*s) { assigned = assigned ? assigned : EOF; goto done; }

        if (conv == 's') {
            uint32_t dst = suppress ? 0 : va_arm_u32(va);
            int maxc = (width > 0) ? width : 0x7FFFFFFF;
            int n = 0;
            while (*s && !isspace((unsigned char)*s) && n < maxc) {
                if (!suppress && dst) st1(mem, dst + (uint32_t)n, (uint8_t)*s);
                s++;
                n++;
            }
            if (n == 0) goto done;
            if (!suppress && dst) st1(mem, dst + (uint32_t)n, 0);
            if (!suppress) assigned++;
            continue;
        }

        /* Extract bounded token up to width for strtol/strtoul/strtod */
        char tok[256];
        int maxc = (width > 0 && width < (int)sizeof(tok) - 1) ? width : (int)sizeof(tok) - 1;
        int n = 0;
        while (s[n] && !isspace((unsigned char)s[n]) && n < maxc) {
            tok[n] = s[n];
            n++;
        }
        tok[n] = '\0';

        if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a') {
            char *endp = NULL;
            double v = strtod(tok, &endp);
            if (endp == tok) goto done;
            s += (endp - tok);
            if (!suppress) {
                uint32_t dst = va_arm_u32(va);
                if (dst) {
                    if (is_l) st8(mem, dst, f64_to_u64(v));
                    else st4(mem, dst, f32_to_u32((float)v));
                }
                assigned++;
            }
        } else {
            int base = 10;
            if (conv == 'x' || conv == 'X' || conv == 'p') base = 16;
            else if (conv == 'o') base = 8;
            else if (conv == 'i') base = 0;
            char *endp = NULL;
            if (conv == 'd' || conv == 'i') {
                long long v = strtoll(tok, &endp, base);
                if (endp == tok) goto done;
                s += (endp - tok);
                if (!suppress) {
                    uint32_t dst = va_arm_u32(va);
                    if (dst) {
                        if (is_ll) st8(mem, dst, (uint64_t)v);
                        else if (is_h) st2(mem, dst, (uint16_t)v);
                        else if (is_hh) st1(mem, dst, (uint8_t)v);
                        else st4(mem, dst, (uint32_t)(int32_t)v);
                    }
                    assigned++;
                }
            } else {
                unsigned long long v = strtoull(tok, &endp, base);
                if (endp == tok) goto done;
                s += (endp - tok);
                if (!suppress) {
                    uint32_t dst = va_arm_u32(va);
                    if (dst) {
                        if (is_ll) st8(mem, dst, (uint64_t)v);
                        else if (is_h) st2(mem, dst, (uint16_t)v);
                        else if (is_hh) st1(mem, dst, (uint8_t)v);
                        else st4(mem, dst, (uint32_t)v);
                    }
                    assigned++;
                }
            }
        }
    }
done:
    if (out_consumed) *out_consumed = (int)(s - src);
    return assigned;
}

/* =========================================================================
 * GNU libstdc++.6 C++98 ABI Helpers (std::string, ostringstream, RB-tree, list)
 * ========================================================================= */
#define EMPTY_REP_M_P (GUEST_EMPTY_STR_REP_VA + 12u)

static uint32_t gstr_alloc_rep(uint8_t *mem, const char *s, uint32_t len) {
    if (len == 0) return EMPTY_REP_M_P;
    uint32_t cap = len;
    if (cap < 15u) cap = 15u;
    uint32_t rep = guest_malloc(mem, 12u + cap + 1u);
    if (!rep) return EMPTY_REP_M_P;
    st4(mem, rep + 0u, len);
    st4(mem, rep + 4u, cap);
    st4(mem, rep + 8u, 0u); /* unique owner refcount = 0 */
    uint32_t mp = rep + 12u;
    if (s && len) memcpy(mem + mp, s, len);
    mem[mp + len] = '\0';
    return mp;
}

static uint32_t gstr_get_mp(uint8_t *mem, uint32_t str_va) {
    if (!str_va) return EMPTY_REP_M_P;
    uint32_t mp = ld4(mem, str_va);
    return mp ? mp : EMPTY_REP_M_P;
}

static uint32_t gstr_get_len(uint8_t *mem, uint32_t mp) {
    if (mp <= 12u || mp == EMPTY_REP_M_P) return 0;
    return ld4(mem, mp - 12u);
}

static uint32_t gstr_get_cap(uint8_t *mem, uint32_t mp) {
    if (mp <= 12u || mp == EMPTY_REP_M_P) return 0;
    return ld4(mem, mp - 8u);
}

static void gstr_dispose_mp(uint8_t *mem, uint32_t mp) {
    if (!mp || mp == EMPTY_REP_M_P || mp <= 12u) return;
    uint32_t rep = mp - 12u;
    if (rep == GUEST_EMPTY_STR_REP_VA) return;
    EnterCriticalSection(&g_str_lock);
    int32_t old = (int32_t)ld4(mem, rep + 8u);
    st4(mem, rep + 8u, (uint32_t)(old - 1));
    LeaveCriticalSection(&g_str_lock);
    if (old <= 0) guest_free(mem, rep);
}

static void gstr_assign_bytes(uint8_t *mem, uint32_t this_va, const char *data, uint32_t len) {
    if (!this_va) return;
    uint32_t old_mp = gstr_get_mp(mem, this_va);
    if (len == 0) {
        gstr_dispose_mp(mem, old_mp);
        st4(mem, this_va, EMPTY_REP_M_P);
        return;
    }
    /* Copy data first in case data aliases old_mp */
    char *tmp = (char *)malloc(len + 1u);
    if (tmp) {
        if (data) memcpy(tmp, data, len);
        tmp[len] = '\0';
    }
    uint32_t cap = gstr_get_cap(mem, old_mp);
    int32_t refc = (old_mp != EMPTY_REP_M_P && old_mp > 12u) ? (int32_t)ld4(mem, old_mp - 4u) : 1;
    if (old_mp != EMPTY_REP_M_P && refc <= 0 && cap >= len) {
        if (tmp) memcpy(mem + old_mp, tmp, len);
        mem[old_mp + len] = '\0';
        st4(mem, old_mp - 12u, len);
    } else {
        uint32_t new_mp = gstr_alloc_rep(mem, tmp ? tmp : data, len);
        gstr_dispose_mp(mem, old_mp);
        st4(mem, this_va, new_mp);
    }
    free(tmp);
}

static void gstr_append_bytes(uint8_t *mem, uint32_t this_va, const char *data, uint32_t add_len) {
    if (!this_va || add_len == 0) return;
    uint32_t mp = gstr_get_mp(mem, this_va);
    uint32_t old_len = gstr_get_len(mem, mp);
    uint32_t new_len = old_len + add_len;
    char *buf = (char *)malloc(new_len + 1u);
    if (!buf) return;
    if (old_len) memcpy(buf, mem + mp, old_len);
    if (data) memcpy(buf + old_len, data, add_len);
    buf[new_len] = '\0';
    uint32_t cap = gstr_get_cap(mem, mp);
    int32_t refc = (mp != EMPTY_REP_M_P && mp > 12u) ? (int32_t)ld4(mem, mp - 4u) : 1;
    if (mp != EMPTY_REP_M_P && refc <= 0 && cap >= new_len) {
        memcpy(mem + mp, buf, new_len + 1u);
        st4(mem, mp - 12u, new_len);
    } else {
        uint32_t new_cap = (cap * 2u > new_len) ? (cap * 2u) : new_len;
        if (new_cap < 15u) new_cap = 15u;
        uint32_t rep = guest_malloc(mem, 12u + new_cap + 1u);
        if (rep) {
            st4(mem, rep + 0u, new_len);
            st4(mem, rep + 4u, new_cap);
            st4(mem, rep + 8u, 0u);
            memcpy(mem + rep + 12u, buf, new_len + 1u);
            gstr_dispose_mp(mem, mp);
            st4(mem, this_va, rep + 12u);
        }
    }
    free(buf);
}

/* Host stringstream / ostringstream storage keyed by guest ss_va and ostream_va */
typedef struct {
    uint32_t va;
    uint32_t ostream_va;
    char *buf;
    size_t len;
    size_t cap;
    int active;
} GuestStreamSlot;

#define MAX_STREAMS 256
static GuestStreamSlot g_streams[MAX_STREAMS];

/* Guest basic_ios -> basic_streambuf bindings (for custom/guest streambufs such as basic_stringstream<..., SAllocator>) */
typedef struct {
    uint32_t ios_va;
    uint32_t sb_va;
    int active;
} GuestIosBufSlot;

#define MAX_IOS_BUFS 256
static GuestIosBufSlot g_ios_bufs[MAX_IOS_BUFS];

static void ios_buf_unregister_ios(uint32_t ios_va) {
    if (!ios_va) return;
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    for (int i = 0; i < MAX_IOS_BUFS; i++) {
        if (g_ios_bufs[i].active && g_ios_bufs[i].ios_va == ios_va) {
            g_ios_bufs[i].active = 0;
        }
    }
    LeaveCriticalSection(&g_rt_lock);
}

static void ios_buf_unregister_sb(uint32_t sb_va) {
    if (!sb_va) return;
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    for (int i = 0; i < MAX_IOS_BUFS; i++) {
        if (g_ios_bufs[i].active && g_ios_bufs[i].sb_va == sb_va) {
            g_ios_bufs[i].active = 0;
        }
    }
    LeaveCriticalSection(&g_rt_lock);
}

static void ios_buf_unregister_range(uint32_t base_va, uint32_t size) {
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    for (int i = 0; i < MAX_IOS_BUFS; i++) {
        if (g_ios_bufs[i].active) {
            uint32_t iv = g_ios_bufs[i].ios_va;
            uint32_t sv = g_ios_bufs[i].sb_va;
            if ((iv >= base_va && iv < base_va + size) || (sv >= base_va && sv < base_va + size)) {
                g_ios_bufs[i].active = 0;
            }
        }
    }
    LeaveCriticalSection(&g_rt_lock);
}

static void ios_buf_register(uint32_t ios_va, uint32_t sb_va) {
    if (!ios_va) return;
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    int free_idx = -1;
    for (int i = 0; i < MAX_IOS_BUFS; i++) {
        if (g_ios_bufs[i].active && g_ios_bufs[i].ios_va == ios_va) {
            g_ios_bufs[i].sb_va = sb_va;
            g_ios_bufs[i].active = (sb_va != 0);
            LeaveCriticalSection(&g_rt_lock);
            return;
        }
        if (!g_ios_bufs[i].active && free_idx < 0) free_idx = i;
    }
    if (sb_va) {
        int idx = (free_idx >= 0) ? free_idx : 0;
        g_ios_bufs[idx].ios_va = ios_va;
        g_ios_bufs[idx].sb_va = sb_va;
        g_ios_bufs[idx].active = 1;
    }
    LeaveCriticalSection(&g_rt_lock);
}

static uint32_t ios_buf_lookup(uint32_t ios_va) {
    if (!ios_va) return 0;
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    uint32_t sb = 0;
    for (int i = 0; i < MAX_IOS_BUFS; i++) {
        if (g_ios_bufs[i].active && g_ios_bufs[i].ios_va == ios_va) {
            sb = g_ios_bufs[i].sb_va;
            break;
        }
    }
    LeaveCriticalSection(&g_rt_lock);
    return sb;
}

static uint32_t find_guest_sb_for_ostream(const uint8_t *mem, uint32_t ostream_va) {
    if (ostream_va < 0x1000u || ostream_va >= (GUEST_MEM_SIZE - 16u)) return 0;
    uint32_t vptr = ld4(mem, ostream_va);
    if (vptr >= 0x00001010u && vptr < 0x00800000u && (vptr & 3u) == 0u) {
        /* Synthetic libstdc++ vtables live in the 0x750000..0x800000 arena;
           their address points also carry the virtual-base offset at -0xc. */
        int32_t vbase_off = (int32_t)ld4(mem, vptr - 12u);
        if (vbase_off >= -0x200 && vbase_off <= 0x200) {
            uint32_t ios_va = ostream_va + (uint32_t)vbase_off;
            uint32_t sb = ios_buf_lookup(ios_va);
            if (sb) return sb;
        }
    }
    return ios_buf_lookup(ostream_va);
}

static uint32_t streambuf_sputn_guest(Cpu *c, uint8_t *mem, uint32_t sb_va, const char *s, size_t slen) {
    if (!sb_va || !s || slen == 0) return 0;
    uint32_t sb_vptr = ld4(mem, sb_va);
    if (sb_vptr >= 0x00750000u && sb_vptr < 0x00800000u) {
        /* Synthetic libstdc++ basic_stringbuf: append into its internal std::string
           (_M_string at sb+0x24), then expose pbase/pptr/epptr for guest-inlined str(). */
        uint32_t str_va = sb_va + 0x24u;
        gstr_append_bytes(mem, str_va, s, (uint32_t)slen);
        uint32_t mp = gstr_get_mp(mem, str_va);
        uint32_t len = gstr_get_len(mem, mp);
        uint32_t cap = gstr_get_cap(mem, mp);
        if (mp == EMPTY_REP_M_P) { len = 0; cap = 0; }
        st4(mem, sb_va + 0x10u, mp);          /* pbase */
        st4(mem, sb_va + 0x14u, mp + len);    /* pptr */
        st4(mem, sb_va + 0x18u, mp + cap);    /* epptr */
        st4(mem, sb_va + 0x0cu, 0u);          /* egptr = 0 so inline str() uses pbase..pptr */
        return (uint32_t)slen;
    }
    uint32_t overflow_fn = (sb_vptr >= 0x00001000u && sb_vptr < 0x0074A000u) ? ld4(mem, sb_vptr + 52u) : 0;
    uint32_t save_r0 = c->r0, save_r1 = c->r1, save_r2 = c->r2, save_r3 = c->r3;
    uint32_t save_r12 = c->r12, save_lr = c->lr, save_pc = c->pc;
    uint32_t written = 0;
    for (size_t i = 0; i < slen; i++) {
        uint8_t ch = (uint8_t)s[i];
        uint32_t pptr = ld4(mem, sb_va + 20u);
        uint32_t epptr = ld4(mem, sb_va + 24u);
        if (pptr && pptr < epptr) {
            st1(mem, pptr, ch);
            st4(mem, sb_va + 20u, pptr + 1u);
            written++;
        } else if (overflow_fn) {
            c->r0 = sb_va;
            c->r1 = (uint32_t)ch;
            c->lr = save_lr;
            call_indirect(c, mem, overflow_fn);
            if (c->r0 == 0xFFFFFFFFu) break;
            written++;
        } else {
            break;
        }
    }
    c->r0 = save_r0; c->r1 = save_r1; c->r2 = save_r2; c->r3 = save_r3;
    c->r12 = save_r12; c->lr = save_lr; c->pc = save_pc;
    return written;
}

static GuestStreamSlot *stream_create(uint32_t va, uint32_t ostream_va) {
    ensure_init();
    ios_buf_unregister_range(va, 128u);
    EnterCriticalSection(&g_rt_lock);
    GuestStreamSlot *slot = NULL;
    GuestStreamSlot *free_slot = NULL;
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (g_streams[i].active && g_streams[i].va == va) {
            slot = &g_streams[i];
            break;
        }
        if (!g_streams[i].active && !free_slot) free_slot = &g_streams[i];
    }
    if (!slot) slot = free_slot ? free_slot : &g_streams[0];
    if (!slot->buf) {
        slot->cap = 128;
        slot->buf = (char *)malloc(slot->cap);
    }
    slot->va = va;
    slot->ostream_va = ostream_va ? ostream_va : va;
    slot->len = 0;
    if (slot->buf) slot->buf[0] = '\0';
    slot->active = 1;
    LeaveCriticalSection(&g_rt_lock);
    return slot;
}

static GuestStreamSlot *stream_get(uint32_t va, int create) {
    if (create) {
        ensure_init();
        EnterCriticalSection(&g_rt_lock);
        for (int i = 0; i < MAX_STREAMS; i++) {
            if (g_streams[i].active && (g_streams[i].va == va || g_streams[i].ostream_va == va)) {
                GuestStreamSlot *s = &g_streams[i];
                LeaveCriticalSection(&g_rt_lock);
                return s;
            }
        }
        LeaveCriticalSection(&g_rt_lock);
        return stream_create(va, va);
    }
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    GuestStreamSlot *slot = NULL;
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (g_streams[i].active && (g_streams[i].va == va || g_streams[i].ostream_va == va)) {
            slot = &g_streams[i];
            break;
        }
    }
    LeaveCriticalSection(&g_rt_lock);
    return slot;
}

static void stream_append(Cpu *c, uint8_t *mem, uint32_t va, const char *s, size_t slen) {
    if (!s || slen == 0) return;
    uint32_t sb_va = find_guest_sb_for_ostream(mem, va);
    if (sb_va) {
        streambuf_sputn_guest(c, mem, sb_va, s, slen);
        return;
    }
    GuestStreamSlot *st = stream_get(va, 1);
    if (!st) return;
    EnterCriticalSection(&g_rt_lock);
    if (st->len + slen + 1u > st->cap) {
        size_t ncap = (st->cap ? st->cap * 2u : 128u);
        while (ncap < st->len + slen + 1u) ncap *= 2u;
        char *nb = (char *)realloc(st->buf, ncap);
        if (nb) { st->buf = nb; st->cap = ncap; }
    }
    if (st->buf && st->len + slen + 1u <= st->cap) {
        memcpy(st->buf + st->len, s, slen);
        st->len += slen;
        st->buf[st->len] = '\0';
    }
    LeaveCriticalSection(&g_rt_lock);
}

static void stream_destroy(uint32_t va) {
    ensure_init();
    EnterCriticalSection(&g_rt_lock);
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (g_streams[i].active && (g_streams[i].va == va || g_streams[i].ostream_va == va)) {
            free(g_streams[i].buf);
            g_streams[i].buf = NULL;
            g_streams[i].len = g_streams[i].cap = 0;
            g_streams[i].ostream_va = 0;
            g_streams[i].active = 0;
        }
    }
    LeaveCriticalSection(&g_rt_lock);
}

/* GNU libstdc++ RB-tree node helpers (+0 color(0=red,1=black), +4 parent, +8 left, +12 right) */
static uint32_t rb_parent(uint8_t *m, uint32_t n) { return ld4(m, n + 4u); }
static uint32_t rb_left(uint8_t *m, uint32_t n)   { return ld4(m, n + 8u); }
static uint32_t rb_right(uint8_t *m, uint32_t n)  { return ld4(m, n + 12u); }
static uint32_t rb_color(uint8_t *m, uint32_t n)  { return ld4(m, n + 0u); }
static void rb_set_parent(uint8_t *m, uint32_t n, uint32_t v) { st4(m, n + 4u, v); }
static void rb_set_left(uint8_t *m, uint32_t n, uint32_t v)   { st4(m, n + 8u, v); }
static void rb_set_right(uint8_t *m, uint32_t n, uint32_t v)  { st4(m, n + 12u, v); }
static void rb_set_color(uint8_t *m, uint32_t n, uint32_t v)  { st4(m, n + 0u, v); }

static uint32_t rb_increment(uint8_t *m, uint32_t x) {
    if (rb_right(m, x) != 0) {
        x = rb_right(m, x);
        while (rb_left(m, x) != 0) x = rb_left(m, x);
    } else {
        uint32_t y = rb_parent(m, x);
        while (x == rb_right(m, y)) {
            x = y;
            y = rb_parent(m, y);
        }
        if (rb_right(m, x) != y) x = y;
    }
    return x;
}

static uint32_t rb_decrement(uint8_t *m, uint32_t x) {
    if (rb_color(m, x) == 0u && rb_parent(m, rb_parent(m, x)) == x) {
        x = rb_right(m, x);
    } else if (rb_left(m, x) != 0) {
        uint32_t y = rb_left(m, x);
        while (rb_right(m, y) != 0) y = rb_right(m, y);
        x = y;
    } else {
        uint32_t y = rb_parent(m, x);
        while (x == rb_left(m, y)) {
            x = y;
            y = rb_parent(m, y);
        }
        x = y;
    }
    return x;
}

static void rb_rotate_left(uint8_t *m, uint32_t x, uint32_t header) {
    uint32_t root = rb_parent(m, header);
    uint32_t y = rb_right(m, x);
    rb_set_right(m, x, rb_left(m, y));
    if (rb_left(m, y) != 0) rb_set_parent(m, rb_left(m, y), x);
    rb_set_parent(m, y, rb_parent(m, x));
    if (x == root) rb_set_parent(m, header, y);
    else if (x == rb_left(m, rb_parent(m, x))) rb_set_left(m, rb_parent(m, x), y);
    else rb_set_right(m, rb_parent(m, x), y);
    rb_set_left(m, y, x);
    rb_set_parent(m, x, y);
}

static void rb_rotate_right(uint8_t *m, uint32_t x, uint32_t header) {
    uint32_t root = rb_parent(m, header);
    uint32_t y = rb_left(m, x);
    rb_set_left(m, x, rb_right(m, y));
    if (rb_right(m, y) != 0) rb_set_parent(m, rb_right(m, y), x);
    rb_set_parent(m, y, rb_parent(m, x));
    if (x == root) rb_set_parent(m, header, y);
    else if (x == rb_right(m, rb_parent(m, x))) rb_set_right(m, rb_parent(m, x), y);
    else rb_set_left(m, rb_parent(m, x), y);
    rb_set_right(m, y, x);
    rb_set_parent(m, x, y);
}

static void rb_insert_and_rebalance(uint8_t *m, int insert_left, uint32_t x, uint32_t p, uint32_t header) {
    rb_set_parent(m, x, p);
    rb_set_left(m, x, 0);
    rb_set_right(m, x, 0);
    rb_set_color(m, x, 0u); /* red */
    if (insert_left) {
        rb_set_left(m, p, x);
        if (p == header) {
            rb_set_parent(m, header, x);
            rb_set_right(m, header, x);
        } else if (p == rb_left(m, header)) {
            rb_set_left(m, header, x);
        }
    } else {
        rb_set_right(m, p, x);
        if (p == rb_right(m, header)) rb_set_right(m, header, x);
    }
    while (x != rb_parent(m, header) && rb_color(m, rb_parent(m, x)) == 0u) {
        uint32_t xpp = rb_parent(m, rb_parent(m, x));
        if (rb_parent(m, x) == rb_left(m, xpp)) {
            uint32_t y = rb_right(m, xpp);
            if (y && rb_color(m, y) == 0u) {
                rb_set_color(m, rb_parent(m, x), 1u);
                rb_set_color(m, y, 1u);
                rb_set_color(m, xpp, 0u);
                x = xpp;
            } else {
                if (x == rb_right(m, rb_parent(m, x))) {
                    x = rb_parent(m, x);
                    rb_rotate_left(m, x, header);
                }
                rb_set_color(m, rb_parent(m, x), 1u);
                rb_set_color(m, xpp, 0u);
                rb_rotate_right(m, xpp, header);
            }
        } else {
            uint32_t y = rb_left(m, xpp);
            if (y && rb_color(m, y) == 0u) {
                rb_set_color(m, rb_parent(m, x), 1u);
                rb_set_color(m, y, 1u);
                rb_set_color(m, xpp, 0u);
                x = xpp;
            } else {
                if (x == rb_left(m, rb_parent(m, x))) {
                    x = rb_parent(m, x);
                    rb_rotate_right(m, x, header);
                }
                rb_set_color(m, rb_parent(m, x), 1u);
                rb_set_color(m, xpp, 0u);
                rb_rotate_left(m, xpp, header);
            }
        }
    }
    rb_set_color(m, rb_parent(m, header), 1u);
}

static uint32_t rb_rebalance_for_erase(uint8_t *m, uint32_t z, uint32_t header) {
    uint32_t root = rb_parent(m, header);
    uint32_t leftmost = rb_left(m, header);
    uint32_t rightmost = rb_right(m, header);
    uint32_t y = z;
    uint32_t x = 0, x_parent = 0;

    if (rb_left(m, y) == 0) {
        x = rb_right(m, y);
    } else if (rb_right(m, y) == 0) {
        x = rb_left(m, y);
    } else {
        y = rb_right(m, y);
        while (rb_left(m, y) != 0) y = rb_left(m, y);
        x = rb_right(m, y);
    }

    if (y != z) {
        rb_set_parent(m, rb_left(m, z), y);
        rb_set_left(m, y, rb_left(m, z));
        if (y != rb_right(m, z)) {
            x_parent = rb_parent(m, y);
            if (x) rb_set_parent(m, x, rb_parent(m, y));
            rb_set_left(m, rb_parent(m, y), x);
            rb_set_right(m, y, rb_right(m, z));
            rb_set_parent(m, rb_right(m, z), y);
        } else {
            x_parent = y;
        }
        if (root == z) rb_set_parent(m, header, y);
        else if (rb_left(m, rb_parent(m, z)) == z) rb_set_left(m, rb_parent(m, z), y);
        else rb_set_right(m, rb_parent(m, z), y);
        rb_set_parent(m, y, rb_parent(m, z));
        uint32_t tc = rb_color(m, y);
        rb_set_color(m, y, rb_color(m, z));
        rb_set_color(m, z, tc);
        y = z;
    } else {
        x_parent = rb_parent(m, y);
        if (x) rb_set_parent(m, x, rb_parent(m, y));
        if (root == z) rb_set_parent(m, header, x);
        else if (rb_left(m, rb_parent(m, z)) == z) rb_set_left(m, rb_parent(m, z), x);
        else rb_set_right(m, rb_parent(m, z), x);
        if (leftmost == z) {
            if (rb_right(m, z) == 0) rb_set_left(m, header, rb_parent(m, z));
            else {
                uint32_t mn = x;
                while (rb_left(m, mn) != 0) mn = rb_left(m, mn);
                rb_set_left(m, header, mn);
            }
        }
        if (rightmost == z) {
            if (rb_left(m, z) == 0) rb_set_right(m, header, rb_parent(m, z));
            else {
                uint32_t mx = x;
                while (rb_right(m, mx) != 0) mx = rb_right(m, mx);
                rb_set_right(m, header, mx);
            }
        }
    }

    if (rb_color(m, y) != 0u) {
        while (x != rb_parent(m, header) && (x == 0 || rb_color(m, x) == 1u)) {
            if (x == rb_left(m, x_parent)) {
                uint32_t w = rb_right(m, x_parent);
                if (rb_color(m, w) == 0u) {
                    rb_set_color(m, w, 1u);
                    rb_set_color(m, x_parent, 0u);
                    rb_rotate_left(m, x_parent, header);
                    w = rb_right(m, x_parent);
                }
                if ((rb_left(m, w) == 0 || rb_color(m, rb_left(m, w)) == 1u) &&
                    (rb_right(m, w) == 0 || rb_color(m, rb_right(m, w)) == 1u)) {
                    rb_set_color(m, w, 0u);
                    x = x_parent;
                    x_parent = rb_parent(m, x_parent);
                } else {
                    if (rb_right(m, w) == 0 || rb_color(m, rb_right(m, w)) == 1u) {
                        if (rb_left(m, w)) rb_set_color(m, rb_left(m, w), 1u);
                        rb_set_color(m, w, 0u);
                        rb_rotate_right(m, w, header);
                        w = rb_right(m, x_parent);
                    }
                    rb_set_color(m, w, rb_color(m, x_parent));
                    rb_set_color(m, x_parent, 1u);
                    if (rb_right(m, w)) rb_set_color(m, rb_right(m, w), 1u);
                    rb_rotate_left(m, x_parent, header);
                    break;
                }
            } else {
                uint32_t w = rb_left(m, x_parent);
                if (rb_color(m, w) == 0u) {
                    rb_set_color(m, w, 1u);
                    rb_set_color(m, x_parent, 0u);
                    rb_rotate_right(m, x_parent, header);
                    w = rb_left(m, x_parent);
                }
                if ((rb_right(m, w) == 0 || rb_color(m, rb_right(m, w)) == 1u) &&
                    (rb_left(m, w) == 0 || rb_color(m, rb_left(m, w)) == 1u)) {
                    rb_set_color(m, w, 0u);
                    x = x_parent;
                    x_parent = rb_parent(m, x_parent);
                } else {
                    if (rb_left(m, w) == 0 || rb_color(m, rb_left(m, w)) == 1u) {
                        if (rb_right(m, w)) rb_set_color(m, rb_right(m, w), 1u);
                        rb_set_color(m, w, 0u);
                        rb_rotate_left(m, w, header);
                        w = rb_left(m, x_parent);
                    }
                    rb_set_color(m, w, rb_color(m, x_parent));
                    rb_set_color(m, x_parent, 1u);
                    if (rb_left(m, w)) rb_set_color(m, rb_left(m, w), 1u);
                    rb_rotate_right(m, x_parent, header);
                    break;
                }
            }
        }
        if (x) rb_set_color(m, x, 1u);
    }
    return y;
}

/* =========================================================================
 * Win32 Pthreads + Mutexes + Async AIO/SIGIO
 * ========================================================================= */
#define MAX_GTHREADS 64
#define GTHREAD_STACK_BASE 0x1D000000u
#define GTHREAD_STACK_SIZE 0x00080000u /* 512 KiB per thread */

typedef struct {
    int in_use;
    HANDLE hThread;
    DWORD win_tid;
    uint32_t id;
    uint32_t entry_va;
    uint32_t arg_va;
    uint32_t stack_top;
    uint32_t retval;
    volatile LONG canceled;
    uint8_t *mem;
} GuestThread;

static GuestThread g_threads[MAX_GTHREADS];
static uint32_t g_next_tid = 10;

static DWORD WINAPI guest_thread_trampoline(LPVOID param) {
    GuestThread *gt = (GuestThread *)param;
    Cpu c;
    memset(&c, 0, sizeof(c));
    c.sp = gt->stack_top;
    c.r0 = gt->arg_va;
    c.lr = 0;
    call_target(&c, gt->mem, gt->entry_va);
    gt->retval = c.r0;
    return 0;
}

static GuestThread *find_gthread_by_id(uint32_t tid) {
    for (int i = 0; i < MAX_GTHREADS; i++) {
        if (g_threads[i].in_use && g_threads[i].id == tid) return &g_threads[i];
    }
    return NULL;
}

static GuestThread *find_current_gthread(void) {
    DWORD wtid = GetCurrentThreadId();
    for (int i = 0; i < MAX_GTHREADS; i++) {
        if (g_threads[i].in_use && g_threads[i].win_tid == wtid) return &g_threads[i];
    }
    return NULL;
}

#define MAX_GMUTEXES 4096
#define MUTEX_MAGIC 0xCA7E0000u
static CRITICAL_SECTION g_mutexes[MAX_GMUTEXES];
static int g_mutex_used[MAX_GMUTEXES];

static CRITICAL_SECTION *get_or_init_mutex(uint8_t *mem, uint32_t va) {
    ensure_init();
    if (!va) return NULL;
    uint32_t val = ld4(mem, va);
    if ((val & 0xFFFF0000u) == MUTEX_MAGIC) {
        uint32_t idx = val & 0xFFFFu;
        if (idx < MAX_GMUTEXES && g_mutex_used[idx]) return &g_mutexes[idx];
    }
    EnterCriticalSection(&g_rt_lock);
    val = ld4(mem, va);
    if ((val & 0xFFFF0000u) == MUTEX_MAGIC) {
        uint32_t idx = val & 0xFFFFu;
        if (idx < MAX_GMUTEXES && g_mutex_used[idx]) {
            LeaveCriticalSection(&g_rt_lock);
            return &g_mutexes[idx];
        }
    }
    for (int i = 0; i < MAX_GMUTEXES; i++) {
        if (!g_mutex_used[i]) {
            g_mutex_used[i] = 1;
            InitializeCriticalSection(&g_mutexes[i]);
            st4(mem, va, MUTEX_MAGIC | (uint32_t)i);
            LeaveCriticalSection(&g_rt_lock);
            return &g_mutexes[i];
        }
    }
    LeaveCriticalSection(&g_rt_lock);
    return &g_mutexes[0];
}

static void destroy_gmutex(uint8_t *mem, uint32_t va) {
    ensure_init();
    if (!va) return;
    EnterCriticalSection(&g_rt_lock);
    uint32_t val = ld4(mem, va);
    if ((val & 0xFFFF0000u) == MUTEX_MAGIC) {
        uint32_t idx = val & 0xFFFFu;
        if (idx < MAX_GMUTEXES && g_mutex_used[idx]) {
            DeleteCriticalSection(&g_mutexes[idx]);
            g_mutex_used[idx] = 0;
            st4(mem, va, 0u);
        }
    }
    LeaveCriticalSection(&g_rt_lock);
}

#define MAX_GCONDS 256
#define COND_MAGIC 0xC0D00000u
typedef struct {
    uint32_t va;
    CONDITION_VARIABLE cv;
    int used;
} GuestCondSlot;
static GuestCondSlot g_conds[MAX_GCONDS];

static GuestCondSlot *get_or_init_gcond(uint8_t *mem, uint32_t va) {
    ensure_init();
    if (!va) return NULL;
    uint32_t val = ld4(mem, va);
    if ((val & 0xFFFF0000u) == COND_MAGIC) {
        uint32_t idx = val & 0xFFFFu;
        if (idx < MAX_GCONDS && g_conds[idx].used) return &g_conds[idx];
    }
    EnterCriticalSection(&g_cond_cs);
    val = ld4(mem, va);
    if ((val & 0xFFFF0000u) == COND_MAGIC) {
        uint32_t idx = val & 0xFFFFu;
        if (idx < MAX_GCONDS && g_conds[idx].used) {
            LeaveCriticalSection(&g_cond_cs);
            return &g_conds[idx];
        }
    }
    for (int i = 0; i < MAX_GCONDS; i++) {
        if (!g_conds[i].used) {
            g_conds[i].used = 1;
            g_conds[i].va = va;
            InitializeConditionVariable(&g_conds[i].cv);
            st4(mem, va, COND_MAGIC | (uint32_t)i);
            LeaveCriticalSection(&g_cond_cs);
            return &g_conds[i];
        }
    }
    LeaveCriticalSection(&g_cond_cs);
    return &g_conds[0];
}

/* Signal + AIO (SIGIO = 0x17) */
static volatile uint32_t g_sigio_handler = 0;
static volatile uint32_t g_sigmask = 0;
static volatile LONG g_sigio_pending = 0;

typedef struct {
    int in_use;
    uint32_t aiocb_va;
    volatile int status; /* 0 = done, 36 = EINPROGRESS */
    volatile int32_t nread;
} AioSlot;

#define MAX_AIOS 32
static AioSlot g_aios[MAX_AIOS];

typedef struct {
    uint8_t *mem;
    int slot_idx;
    int fd;
    uint64_t offset;
    uint32_t buf_va;
    uint32_t nbytes;
    int send_sig;
    int signo;
} AioWork;

static DWORD WINAPI aio_worker_proc(LPVOID p) {
    AioWork *w = (AioWork *)p;
    uint8_t *mem = w->mem;
    int32_t n = 0;
    FILE *fp = vfs_host_fp_by_fd(w->fd);
    if (fp && w->buf_va) {
        EnterCriticalSection(&g_rt_lock);
        long saved = ftell(fp);
        if (_fseeki64(fp, (int64_t)w->offset, SEEK_SET) == 0) {
            n = (int32_t)fread(mem + w->buf_va, 1, w->nbytes, fp);
        } else {
            n = -1;
        }
        if (saved >= 0) fseek(fp, saved, SEEK_SET);
        LeaveCriticalSection(&g_rt_lock);
    }
    g_aios[w->slot_idx].nread = n;
    g_aios[w->slot_idx].status = 0;
    if (w->send_sig && w->signo == 0x17) {
        while (g_sigmask & (1u << 0x17)) Sleep(1);
        uint32_t h = g_sigio_handler;
        if (h) {
            Cpu c;
            memset(&c, 0, sizeof(c));
            c.sp = 0x1CEF0000u; /* dedicated signal stack */
            c.r0 = 0x17u;
            call_target(&c, mem, h);
        } else {
            InterlockedExchange(&g_sigio_pending, 1);
        }
    }
    free(w);
    return 0;
}

/* =========================================================================
 * RFC 1321 MD5
 * ========================================================================= */
static void compute_md5(const uint8_t *data, size_t len, uint8_t out16[16]) {
    static const uint32_t k[64] = {
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
    };
    static const uint32_t s[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };
    size_t new_len = len + 1;
    while (new_len % 64 != 56) new_len++;
    uint8_t *msg = (uint8_t *)calloc(1, new_len + 8);
    if (!msg) return;
    if (len) memcpy(msg, data, len);
    msg[len] = 0x80u;
    uint64_t bits = (uint64_t)len * 8u;
    memcpy(msg + new_len, &bits, 8);
    uint32_t a0 = 0x67452301u, b0 = 0xefcdab89u, c0 = 0x98badcfeu, d0 = 0x10325476u;
    for (size_t off = 0; off < new_len + 8; off += 64) {
        uint32_t m[16];
        memcpy(m, msg + off, 64);
        uint32_t a = a0, b = b0, c = c0, d = d0;
        for (int i = 0; i < 64; i++) {
            uint32_t f, g;
            if (i < 16)      { f = (b & c) | ((~b) & d); g = (uint32_t)i; }
            else if (i < 32) { f = (d & b) | ((~d) & c); g = (uint32_t)((5 * i + 1) % 16); }
            else if (i < 48) { f = b ^ c ^ d;            g = (uint32_t)((3 * i + 5) % 16); }
            else             { f = c ^ (b | (~d));       g = (uint32_t)((7 * i) % 16); }
            uint32_t temp = d;
            d = c; c = b;
            uint32_t sum = a + f + k[i] + m[g];
            b = b + ((sum << s[i]) | (sum >> (32 - s[i])));
            a = temp;
        }
        a0 += a; b0 += b; c0 += c; d0 += d;
    }
    free(msg);
    memcpy(out16 + 0, &a0, 4); memcpy(out16 + 4, &b0, 4);
    memcpy(out16 + 8, &c0, 4); memcpy(out16 + 12, &d0, 4);
}

/* =========================================================================
 * CoreGraphics & UIKit Graphics Lightweight Helpers
 * ========================================================================= */
static void cg_write_xform(uint8_t *mem, uint32_t va, float a, float b, float cc, float d, float tx, float ty) {
    if (!va) return;
    st4(mem, va + 0u, f32_to_u32(a));
    st4(mem, va + 4u, f32_to_u32(b));
    st4(mem, va + 8u, f32_to_u32(cc));
    st4(mem, va + 12u, f32_to_u32(d));
    st4(mem, va + 16u, f32_to_u32(tx));
    st4(mem, va + 20u, f32_to_u32(ty));
}

static void cg_read_xform_from_args(Cpu *c, uint8_t *mem, int first_word, float out[6]) {
    ArmVarArg va;
    va_arm_init(&va, c, mem, first_word);
    for (int i = 0; i < 6; i++) out[i] = u32_to_f32(va_arm_u32(&va));
}

/* =========================================================================
 * Main Dispatch Entry Points
 * ========================================================================= */
void imports_dispatch(Cpu *c, uint8_t *mem, const RecompStubEntry *stub) {
    const char *sym = (stub && stub->sym) ? stub->sym : "";
    ensure_init();

    /* Delegate subsystems */
    if (gl_win32_dispatch(c, mem, sym)) return;
    if (audio_win32_dispatch(c, mem, sym)) return;
    if (objc_rt_dispatch(c, mem, sym)) return;

    /* -------------------- CoreGraphics -------------------- */
    if (strcmp(sym, "_CGAffineTransformMakeRotation") == 0) {
        float a = u32_to_f32(c->r1);
        float cs = cosf(a), sn = sinf(a);
        cg_write_xform(mem, c->r0, cs, sn, -sn, cs, 0.0f, 0.0f);
        return;
    }
    if (strcmp(sym, "_CGAffineTransformMakeTranslation") == 0) {
        cg_write_xform(mem, c->r0, 1.0f, 0.0f, 0.0f, 1.0f, u32_to_f32(c->r1), u32_to_f32(c->r2));
        return;
    }
    if (strcmp(sym, "_CGAffineTransformConcat") == 0) {
        float t1[6], t2[6];
        ArmVarArg va; va_arm_init(&va, c, mem, 1);
        for (int i = 0; i < 6; i++) t1[i] = u32_to_f32(va_arm_u32(&va));
        for (int i = 0; i < 6; i++) t2[i] = u32_to_f32(va_arm_u32(&va));
        cg_write_xform(mem, c->r0,
            t1[0]*t2[0] + t1[1]*t2[2], t1[0]*t2[1] + t1[1]*t2[3],
            t1[2]*t2[0] + t1[3]*t2[2], t1[2]*t2[1] + t1[3]*t2[3],
            t1[4]*t2[0] + t1[5]*t2[2] + t2[4], t1[4]*t2[1] + t1[5]*t2[3] + t2[5]);
        return;
    }
    if (strcmp(sym, "_CGAffineTransformRotate") == 0) {
        float t[6]; cg_read_xform_from_args(c, mem, 1, t);
        float ang = u32_to_f32(ld4(mem, c->sp + 12u));
        float cs = cosf(ang), sn = sinf(ang);
        cg_write_xform(mem, c->r0,
            cs*t[0] + sn*t[2], cs*t[1] + sn*t[3],
            -sn*t[0] + cs*t[2], -sn*t[1] + cs*t[3], t[4], t[5]);
        return;
    }
    if (strcmp(sym, "_CGAffineTransformScale") == 0) {
        float t[6]; cg_read_xform_from_args(c, mem, 1, t);
        float sx = u32_to_f32(ld4(mem, c->sp + 12u));
        float sy = u32_to_f32(ld4(mem, c->sp + 16u));
        cg_write_xform(mem, c->r0, t[0]*sx, t[1]*sx, t[2]*sy, t[3]*sy, t[4], t[5]);
        return;
    }
    if (strcmp(sym, "_CGRectInset") == 0) {
        float x = u32_to_f32(c->r1), y = u32_to_f32(c->r2), w = u32_to_f32(c->r3);
        float h = u32_to_f32(ld4(mem, c->sp + 0u));
        float dx = u32_to_f32(ld4(mem, c->sp + 4u)), dy = u32_to_f32(ld4(mem, c->sp + 8u));
        st4(mem, c->r0 + 0u, f32_to_u32(x + dx));
        st4(mem, c->r0 + 4u, f32_to_u32(y + dy));
        st4(mem, c->r0 + 8u, f32_to_u32(w - 2.0f * dx));
        st4(mem, c->r0 + 12u, f32_to_u32(h - 2.0f * dy));
        return;
    }
    if (strcmp(sym, "_CGRectOffset") == 0) {
        float x = u32_to_f32(c->r1), y = u32_to_f32(c->r2), w = u32_to_f32(c->r3);
        float h = u32_to_f32(ld4(mem, c->sp + 0u));
        float dx = u32_to_f32(ld4(mem, c->sp + 4u)), dy = u32_to_f32(ld4(mem, c->sp + 8u));
        st4(mem, c->r0 + 0u, f32_to_u32(x + dx));
        st4(mem, c->r0 + 4u, f32_to_u32(y + dy));
        st4(mem, c->r0 + 8u, f32_to_u32(w));
        st4(mem, c->r0 + 12u, f32_to_u32(h));
        return;
    }
    if (strcmp(sym, "_CGRectGetMinX") == 0)   { c->r0 = f32_to_u32(u32_to_f32(c->r0)); return; }
    if (strcmp(sym, "_CGRectGetMinY") == 0)   { c->r0 = f32_to_u32(u32_to_f32(c->r1)); return; }
    if (strcmp(sym, "_CGRectGetWidth") == 0)  { c->r0 = f32_to_u32(fabsf(u32_to_f32(c->r2))); return; }
    if (strcmp(sym, "_CGRectGetHeight") == 0) { c->r0 = f32_to_u32(fabsf(u32_to_f32(c->r3))); return; }
    if (strcmp(sym, "_CGRectIsEmpty") == 0)   {
        float w = u32_to_f32(c->r2), h = u32_to_f32(c->r3);
        c->r0 = (w <= 0.0f || h <= 0.0f) ? 1u : 0u;
        return;
    }
    if (strcmp(sym, "_CGColorSpaceCreateDeviceRGB") == 0) { c->r0 = 0x22220001u; return; }
    if (strcmp(sym, "_CGColorSpaceRelease") == 0) { return; }
    if (strcmp(sym, "_CGImageGetWidth") == 0 || strcmp(sym, "_CGImageGetHeight") == 0) {
        c->r0 = 64u;
        return;
    }
    if (strncmp(sym, "_CGContext", 10) == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_UIGraphicsBeginImageContext") == 0 ||
        strcmp(sym, "_UIGraphicsEndImageContext") == 0) { return; }
    if (strcmp(sym, "_UIGraphicsGetCurrentContext") == 0) { c->r0 = 0x22220002u; return; }
    if (strcmp(sym, "_UIGraphicsGetImageFromCurrentImageContext") == 0 ||
        strcmp(sym, "_UIImagePNGRepresentation") == 0) { c->r0 = 0; return; }

    /* -------------------- AddressBook & SystemConfiguration -------------------- */
    if (strncmp(sym, "_AB", 3) == 0) {
        if (strcmp(sym, "_ABMultiValueAddValueAndLabel") == 0 ||
            strcmp(sym, "_ABRecordSetValue") == 0) { c->r0 = 1u; return; }
        c->r0 = 0u;
        return;
    }
    if (strcmp(sym, "_SCNetworkReachabilityCreateWithAddress") == 0 ||
        strcmp(sym, "_SCNetworkReachabilityCreateWithName") == 0) {
        c->r0 = 0x33330001u;
        return;
    }
    if (strcmp(sym, "_SCNetworkReachabilityGetFlags") == 0) {
        if (c->r1) st4(mem, c->r1, 0u); /* offline cleanly skips Live/update timeouts */
        c->r0 = 1u;
        return;
    }
    if (strcmp(sym, "_SCNetworkReachabilitySetCallback") == 0 ||
        strcmp(sym, "_SCNetworkReachabilityScheduleWithRunLoop") == 0 ||
        strcmp(sym, "_SCNetworkReachabilityUnscheduleFromRunLoop") == 0) {
        c->r0 = 1u;
        return;
    }

    /* -------------------- libgcc_s.1 -------------------- */
    if (strcmp(sym, "___divsi3") == 0) {
        int32_t a = (int32_t)c->r0, b = (int32_t)c->r1;
        c->r0 = (b == 0) ? 0u : ((a == INT32_MIN && b == -1) ? (uint32_t)INT32_MIN : (uint32_t)(a / b));
        return;
    }
    if (strcmp(sym, "___modsi3") == 0) {
        int32_t a = (int32_t)c->r0, b = (int32_t)c->r1;
        c->r0 = (b == 0) ? 0u : ((a == INT32_MIN && b == -1) ? 0u : (uint32_t)(a % b));
        return;
    }
    if (strcmp(sym, "___udivsi3") == 0) { c->r0 = c->r1 ? (c->r0 / c->r1) : 0u; return; }
    if (strcmp(sym, "___umodsi3") == 0) { c->r0 = c->r1 ? (c->r0 % c->r1) : 0u; return; }
    if (strcmp(sym, "___udivdi3") == 0) {
        uint64_t a = (uint64_t)c->r0 | ((uint64_t)c->r1 << 32);
        uint64_t b = (uint64_t)c->r2 | ((uint64_t)c->r3 << 32);
        uint64_t r = b ? (a / b) : 0u;
        c->r0 = (uint32_t)r; c->r1 = (uint32_t)(r >> 32);
        return;
    }
    if (strcmp(sym, "___umoddi3") == 0) {
        uint64_t a = (uint64_t)c->r0 | ((uint64_t)c->r1 << 32);
        uint64_t b = (uint64_t)c->r2 | ((uint64_t)c->r3 << 32);
        uint64_t r = b ? (a % b) : 0u;
        c->r0 = (uint32_t)r; c->r1 = (uint32_t)(r >> 32);
        return;
    }
    if (strcmp(sym, "___floatundidf") == 0) {
        uint64_t a = (uint64_t)c->r0 | ((uint64_t)c->r1 << 32);
        cpu_ret_f64(c, (double)a);
        return;
    }
    if (strcmp(sym, "__Unwind_SjLj_Register") == 0 ||
        strcmp(sym, "__Unwind_SjLj_Unregister") == 0) {
        return;
    }
    if (strcmp(sym, "__Unwind_SjLj_Resume") == 0) {
        fprintf(stderr, "WARN: _Unwind_SjLj_Resume called (lr=0x%08x)\n", c->lr);
        return;
    }

    /* -------------------- libSystem.B Math (softfp!) -------------------- */
    if (strcmp(sym, "_acosf") == 0)  { c->r0 = f32_to_u32(acosf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_ceilf") == 0)  { c->r0 = f32_to_u32(ceilf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_cosf") == 0)   { c->r0 = f32_to_u32(cosf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_floorf") == 0) { c->r0 = f32_to_u32(floorf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_logf") == 0)   { c->r0 = f32_to_u32(logf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_sinf") == 0)   { c->r0 = f32_to_u32(sinf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_sqrtf") == 0)  { c->r0 = f32_to_u32(sqrtf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_tanf") == 0)   { c->r0 = f32_to_u32(tanf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "_atan2f") == 0) { c->r0 = f32_to_u32(atan2f(u32_to_f32(c->r0), u32_to_f32(c->r1))); return; }
    if (strcmp(sym, "_fmodf") == 0)  { c->r0 = f32_to_u32(fmodf(u32_to_f32(c->r0), u32_to_f32(c->r1))); return; }
    if (strcmp(sym, "_powf") == 0)   { c->r0 = f32_to_u32(powf(u32_to_f32(c->r0), u32_to_f32(c->r1))); return; }

    if (strcmp(sym, "_acos") == 0)   { cpu_ret_f64(c, acos(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_asin") == 0)   { cpu_ret_f64(c, asin(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_atan") == 0)   { cpu_ret_f64(c, atan(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_ceil") == 0)   { cpu_ret_f64(c, ceil(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_cos") == 0)    { cpu_ret_f64(c, cos(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_exp") == 0)    { cpu_ret_f64(c, exp(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_floor") == 0)  { cpu_ret_f64(c, floor(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_log") == 0)    { cpu_ret_f64(c, log(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_log10") == 0)  { cpu_ret_f64(c, log10(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_sin") == 0)    { cpu_ret_f64(c, sin(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_tan") == 0)    { cpu_ret_f64(c, tan(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_atan2") == 0)  { cpu_ret_f64(c, atan2(cpu_arg_f64(c, 0), cpu_arg_f64(c, 1))); return; }
    if (strcmp(sym, "_fmod") == 0)   { cpu_ret_f64(c, fmod(cpu_arg_f64(c, 0), cpu_arg_f64(c, 1))); return; }
    if (strcmp(sym, "_pow") == 0)    { cpu_ret_f64(c, pow(cpu_arg_f64(c, 0), cpu_arg_f64(c, 1))); return; }
    if (strcmp(sym, "_ldexp") == 0)  { cpu_ret_f64(c, ldexp(cpu_arg_f64(c, 0), (int32_t)c->r2)); return; }

    /* -------------------- Memory & Allocator -------------------- */
    if (strcmp(sym, "_malloc") == 0)  { c->r0 = guest_malloc(mem, c->r0); return; }
    if (strcmp(sym, "_free") == 0)    { guest_free(mem, c->r0); return; }
    if (strcmp(sym, "_memcpy") == 0 || strcmp(sym, "___memcpy_chk") == 0) {
        if (c->r0 && c->r1 && c->r2) memcpy(mem + c->r0, mem + c->r1, c->r2);
        return;
    }
    if (strcmp(sym, "_memmove") == 0) {
        if (c->r0 && c->r1 && c->r2) memmove(mem + c->r0, mem + c->r1, c->r2);
        return;
    }
    if (strcmp(sym, "_memset") == 0) {
        if (c->r0 && c->r2) memset(mem + c->r0, (int)(c->r1 & 0xFFu), c->r2);
        return;
    }
    if (strcmp(sym, "_bzero") == 0) {
        if (c->r0 && c->r1) memset(mem + c->r0, 0, c->r1);
        return;
    }
    if (strcmp(sym, "_memcmp") == 0) {
        if (!c->r2) { c->r0 = 0; return; }
        c->r0 = (uint32_t)memcmp(mem + c->r0, mem + c->r1, c->r2);
        return;
    }
    if (strcmp(sym, "_memchr") == 0) {
        const void *p = (c->r0 && c->r2) ? memchr(mem + c->r0, (int)(c->r1 & 0xFFu), c->r2) : NULL;
        c->r0 = p ? (uint32_t)((const uint8_t *)p - mem) : 0u;
        return;
    }

    /* -------------------- Strings, ctype, wide -------------------- */
    if (strcmp(sym, "_strlen") == 0) { c->r0 = c->r0 ? (uint32_t)strlen(gstr(mem, c->r0)) : 0u; return; }
    if (strcmp(sym, "_strcmp") == 0) { c->r0 = (uint32_t)strcmp(gstr(mem, c->r0), gstr(mem, c->r1)); return; }
    if (strcmp(sym, "_strncmp") == 0) { c->r0 = (uint32_t)strncmp(gstr(mem, c->r0), gstr(mem, c->r1), c->r2); return; }
    if (strcmp(sym, "_strcasecmp") == 0) { c->r0 = (uint32_t)_stricmp(gstr(mem, c->r0), gstr(mem, c->r1)); return; }
    if (strcmp(sym, "_strcpy") == 0) { if (c->r0 && c->r1) strcpy((char *)(mem + c->r0), gstr(mem, c->r1)); return; }
    if (strcmp(sym, "_strncpy") == 0) { if (c->r0 && c->r1 && c->r2) strncpy((char *)(mem + c->r0), gstr(mem, c->r1), c->r2); return; }
    if (strcmp(sym, "_strlcpy") == 0) {
        const char *src = gstr(mem, c->r1);
        size_t slen = strlen(src);
        if (c->r0 && c->r2 > 0) {
            size_t cp = slen < (size_t)(c->r2 - 1u) ? slen : (size_t)(c->r2 - 1u);
            if (cp) memcpy(mem + c->r0, src, cp);
            mem[c->r0 + cp] = '\0';
        }
        c->r0 = (uint32_t)slen;
        return;
    }
    if (strcmp(sym, "_strcat") == 0) { if (c->r0 && c->r1) strcat((char *)(mem + c->r0), gstr(mem, c->r1)); return; }
    if (strcmp(sym, "_strncat") == 0) { if (c->r0 && c->r1) strncat((char *)(mem + c->r0), gstr(mem, c->r1), c->r2); return; }
    if (strcmp(sym, "_strchr") == 0) {
        const char *p = c->r0 ? strchr(gstr(mem, c->r0), (int)(int8_t)c->r1) : NULL;
        c->r0 = p ? (uint32_t)((const uint8_t *)p - mem) : 0u;
        return;
    }
    if (strcmp(sym, "_strrchr") == 0) {
        const char *p = c->r0 ? strrchr(gstr(mem, c->r0), (int)(int8_t)c->r1) : NULL;
        c->r0 = p ? (uint32_t)((const uint8_t *)p - mem) : 0u;
        return;
    }
    if (strcmp(sym, "_strstr") == 0) {
        const char *p = (c->r0 && c->r1) ? strstr(gstr(mem, c->r0), gstr(mem, c->r1)) : NULL;
        c->r0 = p ? (uint32_t)((const uint8_t *)p - mem) : 0u;
        return;
    }
    if (strcmp(sym, "_strtok") == 0) {
        static char *g_strtok_save = NULL;
        EnterCriticalSection(&g_rt_lock);
        const char *delim = gstr(mem, c->r1);
        char *res;
        if (c->r0) {
            res = strtok((char *)(mem + c->r0), delim);
            g_strtok_save = res;
        } else {
            res = g_strtok_save ? strtok(NULL, delim) : NULL;
            g_strtok_save = res;
        }
        c->r0 = res ? (uint32_t)((uint8_t *)res - mem) : 0u;
        LeaveCriticalSection(&g_rt_lock);
        return;
    }
    if (strcmp(sym, "_atoi") == 0) { c->r0 = (uint32_t)atoi(gstr(mem, c->r0)); return; }
    if (strcmp(sym, "_atof") == 0) { cpu_ret_f64(c, atof(gstr(mem, c->r0))); return; }
    if (strcmp(sym, "_strtod") == 0) {
        const char *s = gstr(mem, c->r0);
        char *endp = NULL;
        double d = strtod(s, &endp);
        if (c->r1) st4(mem, c->r1, (endp && *s) ? (c->r0 + (uint32_t)(endp - s)) : c->r0);
        cpu_ret_f64(c, d);
        return;
    }
    if (strcmp(sym, "_strtol") == 0) {
        const char *s = gstr(mem, c->r0);
        char *endp = NULL;
        long v = strtol(s, &endp, (int32_t)c->r2);
        if (c->r1) st4(mem, c->r1, (endp && *s) ? (c->r0 + (uint32_t)(endp - s)) : c->r0);
        c->r0 = (uint32_t)(int32_t)v;
        return;
    }
    if (strcmp(sym, "___maskrune") == 0) {
        uint32_t ch = c->r0, mask = c->r1;
        if (ch < 256u) {
            uint32_t flags = ld4(mem, GUEST_RUNELOCALE_VA + 0x34u + ch * 4u);
            c->r0 = flags & mask;
        } else {
            c->r0 = 0u;
        }
        return;
    }
    if (strcmp(sym, "___tolower") == 0) {
        c->r0 = (uint32_t)tolower((int)(int32_t)c->r0);
        return;
    }
    /* Wide strings (ARM 32-bit UTF-32 wchar_t in guest memory!) */
    if (strcmp(sym, "_wcslen") == 0) {
        uint32_t p = c->r0, n = 0;
        while (p && ld4(mem, p) != 0) { p += 4; n++; }
        c->r0 = n;
        return;
    }
    if (strcmp(sym, "_wcscpy") == 0) {
        uint32_t dst = c->r0, src = c->r1, i = 0;
        if (dst && src) {
            for (;;) {
                uint32_t ch = ld4(mem, src + i);
                st4(mem, dst + i, ch);
                if (!ch) break;
                i += 4;
            }
        }
        return;
    }
    if (strcmp(sym, "_wcscmp") == 0) {
        uint32_t a = c->r0, b = c->r1, i = 0;
        int32_t res = 0;
        for (;;) {
            uint32_t ca = a ? ld4(mem, a + i) : 0;
            uint32_t cb = b ? ld4(mem, b + i) : 0;
            if (ca != cb) { res = (ca < cb) ? -1 : 1; break; }
            if (ca == 0) break;
            i += 4;
        }
        c->r0 = (uint32_t)res;
        return;
    }
    if (strcmp(sym, "_wmemchr") == 0) {
        uint32_t p = c->r0, ch = c->r1, n = c->r2;
        uint32_t out = 0;
        for (uint32_t i = 0; p && i < n; i++) {
            if (ld4(mem, p + i * 4u) == ch) { out = p + i * 4u; break; }
        }
        c->r0 = out;
        return;
    }
    if (strcmp(sym, "_wmemcmp") == 0) {
        uint32_t a = c->r0, b = c->r1, n = c->r2;
        int32_t res = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t ca = ld4(mem, a + i * 4u), cb = ld4(mem, b + i * 4u);
            if (ca != cb) { res = (ca < cb) ? -1 : 1; break; }
        }
        c->r0 = (uint32_t)res;
        return;
    }
    if (strcmp(sym, "_wmemcpy") == 0) {
        if (c->r0 && c->r1 && c->r2) memcpy(mem + c->r0, mem + c->r1, c->r2 * 4u);
        return;
    }
    if (strcmp(sym, "_wmemmove") == 0) {
        if (c->r0 && c->r1 && c->r2) memmove(mem + c->r0, mem + c->r1, c->r2 * 4u);
        return;
    }
    if (strcmp(sym, "_swprintf") == 0) {
        /* swprintf(wchar_t* ws, size_t len, const wchar_t* fmt, ...) */
        uint32_t ws = c->r0, cap = c->r1, wfmt = c->r2;
        char fmt8[512];
        size_t fi = 0;
        for (uint32_t i = 0; wfmt && fi + 1 < sizeof(fmt8); i += 4) {
            uint32_t ch = ld4(mem, wfmt + i);
            if (!ch) break;
            fmt8[fi++] = (char)(ch & 0x7Fu);
        }
        fmt8[fi] = '\0';
        char out8[2048];
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 3);
        int n = flex_vsnprintf(out8, sizeof(out8), fmt8, &fv, mem);
        if (ws && cap > 0) {
            size_t lim = ((size_t)n < cap - 1u) ? (size_t)n : (cap - 1u);
            for (size_t i = 0; i < lim; i++) st4(mem, ws + (uint32_t)(i * 4u), (uint8_t)out8[i]);
            st4(mem, ws + (uint32_t)(lim * 4u), 0u);
        }
        c->r0 = (uint32_t)n;
        return;
    }

    /* -------------------- Formatted I/O -------------------- */
    if (strcmp(sym, "_sprintf") == 0) {
        char *dst = c->r0 ? (char *)(mem + c->r0) : NULL;
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 2);
        c->r0 = (uint32_t)flex_vsnprintf(dst, 65536u, gstr(mem, c->r1), &fv, mem);
        return;
    }
    if (strcmp(sym, "___sprintf_chk") == 0) {
        /* ___sprintf_chk(dst, flag, slen, fmt, ...) */
        char *dst = c->r0 ? (char *)(mem + c->r0) : NULL;
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 4);
        c->r0 = (uint32_t)flex_vsnprintf(dst, 65536u, gstr(mem, c->r3), &fv, mem);
        return;
    }
    if (strcmp(sym, "_snprintf") == 0) {
        char *dst = c->r0 ? (char *)(mem + c->r0) : NULL;
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 3);
        c->r0 = (uint32_t)flex_vsnprintf(dst, c->r1, gstr(mem, c->r2), &fv, mem);
        return;
    }
    if (strcmp(sym, "_vsprintf") == 0) {
        char *dst = c->r0 ? (char *)(mem + c->r0) : NULL;
        FlexVa fv = {0}; fv.use_mem_ap = 1; fv.mem = mem; fv.ap_guest = c->r2;
        c->r0 = (uint32_t)flex_vsnprintf(dst, 65536u, gstr(mem, c->r1), &fv, mem);
        return;
    }
    if (strcmp(sym, "_printf") == 0) {
        char buf[2048];
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 1);
        int n = flex_vsnprintf(buf, sizeof(buf), gstr(mem, c->r0), &fv, mem);
        fwrite(buf, 1, (n > 0 && n < (int)sizeof(buf)) ? (size_t)n : strlen(buf), stdout);
        c->r0 = (uint32_t)n;
        return;
    }
    if (strcmp(sym, "_vprintf") == 0) {
        char buf[2048];
        FlexVa fv = {0}; fv.use_mem_ap = 1; fv.mem = mem; fv.ap_guest = c->r1;
        int n = flex_vsnprintf(buf, sizeof(buf), gstr(mem, c->r0), &fv, mem);
        fwrite(buf, 1, (n > 0 && n < (int)sizeof(buf)) ? (size_t)n : strlen(buf), stdout);
        c->r0 = (uint32_t)n;
        return;
    }
    if (strcmp(sym, "_fprintf") == 0) {
        char buf[2048];
        FlexVa fv = {0}; fv.mem = mem;
        va_arm_init(&fv.reg_va, c, mem, 2);
        int n = flex_vsnprintf(buf, sizeof(buf), gstr(mem, c->r1), &fv, mem);
        size_t wn = (n > 0 && n < (int)sizeof(buf)) ? (size_t)n : strlen(buf);
        if (c->r0 == GUEST_STDERR_PTR_VA || c->r0 == ld4(mem, GUEST_STDERR_PTR_VA)) fwrite(buf, 1, wn, stderr);
        else {
            FILE *fp = vfs_host_fp(c->r0);
            fwrite(buf, 1, wn, fp ? fp : stderr);
        }
        c->r0 = (uint32_t)n;
        return;
    }
    if (strcmp(sym, "_puts") == 0) { c->r0 = (uint32_t)puts(gstr(mem, c->r0)); return; }
    if (strcmp(sym, "_putchar") == 0) { c->r0 = (uint32_t)putchar((int)c->r0); return; }
    if (strcmp(sym, "_fputc") == 0) {
        FILE *fp = (c->r1 == GUEST_STDERR_PTR_VA || c->r1 == ld4(mem, GUEST_STDERR_PTR_VA)) ? stderr : vfs_host_fp(c->r1);
        c->r0 = (uint32_t)fputc((int)c->r0, fp ? fp : stderr);
        return;
    }
    if (strcmp(sym, "_fputs") == 0) {
        const char *s = gstr(mem, c->r0);
        FILE *fp = (c->r1 == GUEST_STDERR_PTR_VA || c->r1 == ld4(mem, GUEST_STDERR_PTR_VA)) ? stderr : vfs_host_fp(c->r1);
        c->r0 = (uint32_t)fputs(s, fp ? fp : stderr);
        return;
    }
    if (strcmp(sym, "_sscanf") == 0) {
        ArmVarArg va; va_arm_init(&va, c, mem, 2);
        c->r0 = (uint32_t)guest_vsscanf(gstr(mem, c->r0), gstr(mem, c->r1), &va, mem, NULL);
        return;
    }
    if (strcmp(sym, "_fscanf") == 0) {
        uint32_t fva = c->r0;
        const char *fmt = gstr(mem, c->r1);
        int32_t pos = vfs_ftell(fva);
        char linebuf[1024];
        FILE *fp = vfs_host_fp(fva);
        if (fp) {
            size_t n = fread(linebuf, 1, sizeof(linebuf) - 1, fp);
            linebuf[n] = '\0';
            ArmVarArg va; va_arm_init(&va, c, mem, 2);
            int consumed = 0;
            int rc = guest_vsscanf(linebuf, fmt, &va, mem, &consumed);
            if (pos >= 0 && consumed >= 0) {
                vfs_fseek(fva, pos + consumed, SEEK_SET);
            }
            c->r0 = (uint32_t)rc;
        } else {
            c->r0 = (uint32_t)EOF;
        }
        return;
    }

    /* -------------------- VFS / File / Dir I/O -------------------- */
    if (strcmp(sym, "_fopen") == 0)   { c->r0 = vfs_fopen(mem, gstr(mem, c->r0), gstr(mem, c->r1)); return; }
    if (strcmp(sym, "_fclose") == 0)  { c->r0 = (uint32_t)vfs_fclose(c->r0); return; }
    if (strcmp(sym, "_fread") == 0)   { c->r0 = vfs_fread(mem, c->r0, c->r1, c->r2, c->r3); return; }
    if (strcmp(sym, "_fwrite") == 0)  { c->r0 = vfs_fwrite(mem, c->r0, c->r1, c->r2, c->r3); return; }
    if (strcmp(sym, "_fseek") == 0)   { c->r0 = (uint32_t)vfs_fseek(c->r0, (int32_t)c->r1, (int32_t)c->r2); return; }
    if (strcmp(sym, "_ftell") == 0)   { c->r0 = (uint32_t)vfs_ftell(c->r0); return; }
    if (strcmp(sym, "_fflush") == 0)  { c->r0 = (uint32_t)vfs_fflush(c->r0); return; }
    if (strcmp(sym, "_fileno") == 0)  { c->r0 = (uint32_t)vfs_fileno(c->r0); return; }
    if (strcmp(sym, "_opendir") == 0) { c->r0 = vfs_opendir(mem, gstr(mem, c->r0)); return; }
    if (strcmp(sym, "_readdir") == 0) { c->r0 = vfs_readdir(mem, c->r0); return; }
    if (strcmp(sym, "_closedir") == 0){ c->r0 = (uint32_t)vfs_closedir(c->r0); return; }
    if (strcmp(sym, "_stat") == 0)    { c->r0 = (uint32_t)vfs_stat(gstr(mem, c->r0), c->r1 ? (mem + c->r1) : NULL); return; }
    if (strcmp(sym, "_realpath$DARWIN_EXTSN") == 0) {
        const char *in = gstr(mem, c->r0);
        uint32_t out_va = c->r1;
        char host[512];
        vfs_resolve_path(in, host, sizeof(host), 0);
        if (!out_va) out_va = guest_malloc(mem, 512u);
        if (out_va) {
            strncpy((char *)(mem + out_va), in, 511);
            mem[out_va + 511] = '\0';
        }
        c->r0 = out_va;
        return;
    }
    if (strcmp(sym, "_getcwd") == 0) {
        if (c->r0 && c->r1 > 0) {
            snprintf((char *)(mem + c->r0), c->r1, "%s", "/var/mobile/Applications/Asphalt6HD/Asphalt6.app");
        }
        return;
    }
    if (strcmp(sym, "_chdir") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_getenv") == 0) {
        const char *k = gstr(mem, c->r0);
        if (strcmp(k, "HOME") == 0) {
            static uint32_t g_home_va = 0;
            if (!g_home_va) g_home_va = guest_strdup(mem, "/var/mobile/Applications/Asphalt6HD");
            c->r0 = g_home_va;
        } else {
            c->r0 = 0;
        }
        return;
    }

    /* -------------------- Async I/O & Signals -------------------- */
    if (strcmp(sym, "_sigaction") == 0) {
        int sig = (int)c->r0;
        if (sig == 0x17 && c->r1) {
            uint32_t handler = ld4(mem, c->r1);
            if (c->r2) st4(mem, c->r2, g_sigio_handler);
            g_sigio_handler = handler;
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_sigprocmask") == 0) {
        int how = (int)c->r0;
        uint32_t set_p = c->r1, oset_p = c->r2;
        if (oset_p) st4(mem, oset_p, g_sigmask);
        if (set_p) {
            uint32_t v = ld4(mem, set_p);
            if (how == 1) g_sigmask |= v;        /* SIG_BLOCK */
            else if (how == 2) g_sigmask &= ~v;  /* SIG_UNBLOCK */
            else if (how == 3) g_sigmask = v;    /* SIG_SETMASK */
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_aio_read") == 0) {
        uint32_t cb = c->r0;
        if (!cb) { c->r0 = (uint32_t)-1; return; }
        int fd = (int32_t)ld4(mem, cb + 0u);
        uint64_t off = ld8(mem, cb + 4u);
        uint32_t buf_va = ld4(mem, cb + 12u);
        uint32_t nb = ld4(mem, cb + 16u);
        int notify = (int32_t)ld4(mem, cb + 24u);
        int signo = (int32_t)ld4(mem, cb + 28u);
        EnterCriticalSection(&g_rt_lock);
        int idx = -1;
        for (int i = 0; i < MAX_AIOS; i++) {
            if (!g_aios[i].in_use) { idx = i; break; }
        }
        if (idx < 0) {
            for (int i = 0; i < MAX_AIOS; i++) {
                if (g_aios[i].status == 0) { idx = i; break; }
            }
        }
        if (idx < 0) idx = 0;
        g_aios[idx].in_use = 1;
        g_aios[idx].aiocb_va = cb;
        g_aios[idx].status = 36; /* Darwin EINPROGRESS */
        g_aios[idx].nread = 0;
        LeaveCriticalSection(&g_rt_lock);

        AioWork *w = (AioWork *)malloc(sizeof(AioWork));
        w->mem = mem; w->slot_idx = idx; w->fd = fd; w->offset = off;
        w->buf_va = buf_va; w->nbytes = nb;
        w->send_sig = (notify == 1); w->signo = signo;
        HANDLE ht = CreateThread(NULL, 0, aio_worker_proc, w, 0, NULL);
        if (ht) CloseHandle(ht);
        else aio_worker_proc(w);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_aio_error") == 0) {
        uint32_t cb = c->r0;
        uint32_t st = 0;
        for (int i = 0; i < MAX_AIOS; i++) {
            if (g_aios[i].in_use && g_aios[i].aiocb_va == cb) {
                st = (uint32_t)g_aios[i].status;
                break;
            }
        }
        c->r0 = st;
        return;
    }
    if (strcmp(sym, "_aio_return") == 0) {
        uint32_t cb = c->r0;
        int32_t nr = 0;
        for (int i = 0; i < MAX_AIOS; i++) {
            if (g_aios[i].in_use && g_aios[i].aiocb_va == cb) {
                nr = g_aios[i].nread;
                g_aios[i].in_use = 0;
                break;
            }
        }
        c->r0 = (uint32_t)nr;
        return;
    }

    /* -------------------- Time / Sysctl / System -------------------- */
    if (strcmp(sym, "_mach_absolute_time") == 0) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        uint64_t ticks = (uint64_t)(now.QuadPart - g_qpc_start.QuadPart);
        uint64_t freq = (uint64_t)g_qpc_freq.QuadPart;
        uint64_t sec = ticks / freq;
        uint64_t rem = ticks % freq;
        uint64_t ns = sec * 1000000000ULL + (rem * 1000000000ULL) / freq;
        c->r0 = (uint32_t)ns;
        c->r1 = (uint32_t)(ns >> 32);
        return;
    }
    if (strcmp(sym, "_mach_timebase_info") == 0) {
        if (c->r0) { st4(mem, c->r0, 1u); st4(mem, c->r0 + 4u, 1u); }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_gettimeofday") == 0) {
        if (c->r0) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            uint64_t ticks = (uint64_t)(now.QuadPart - g_qpc_start.QuadPart);
            uint64_t freq = (uint64_t)g_qpc_freq.QuadPart;
            uint64_t us = (ticks / freq) * 1000000ULL + ((ticks % freq) * 1000000ULL) / freq;
            uint32_t sec = (uint32_t)(1700000000ULL + us / 1000000ULL);
            uint32_t usec = (uint32_t)(us % 1000000ULL);
            st4(mem, c->r0 + 0u, sec);
            st4(mem, c->r0 + 4u, usec);
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_time") == 0) {
        uint32_t t = (uint32_t)time(NULL);
        if (c->r0) st4(mem, c->r0, t);
        c->r0 = t;
        return;
    }
    if (strcmp(sym, "_localtime_r") == 0) {
        time_t t = c->r0 ? (time_t)(int32_t)ld4(mem, c->r0) : time(NULL);
        struct tm tmv;
        localtime_s(&tmv, &t);
        if (c->r1) {
            /* Darwin struct tm: sec(0), min(4), hour(8), mday(12), mon(16), year(20), wday(24), yday(28), isdst(32), gmtoff(36), zone(40) */
            st4(mem, c->r1 + 0u, (uint32_t)tmv.tm_sec);
            st4(mem, c->r1 + 4u, (uint32_t)tmv.tm_min);
            st4(mem, c->r1 + 8u, (uint32_t)tmv.tm_hour);
            st4(mem, c->r1 + 12u, (uint32_t)tmv.tm_mday);
            st4(mem, c->r1 + 16u, (uint32_t)tmv.tm_mon);
            st4(mem, c->r1 + 20u, (uint32_t)tmv.tm_year);
            st4(mem, c->r1 + 24u, (uint32_t)tmv.tm_wday);
            st4(mem, c->r1 + 28u, (uint32_t)tmv.tm_yday);
            st4(mem, c->r1 + 32u, (uint32_t)tmv.tm_isdst);
            st4(mem, c->r1 + 36u, 0u);
            st4(mem, c->r1 + 40u, 0u);
        }
        c->r0 = c->r1;
        return;
    }
    if (strcmp(sym, "_usleep") == 0) {
        uint32_t us = c->r0;
        if (us >= 1000u) Sleep(us / 1000u);
        else Sleep(0);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_nanosleep") == 0) {
        if (c->r0) {
            uint32_t sec = ld4(mem, c->r0), nsec = ld4(mem, c->r0 + 4u);
            DWORD ms = sec * 1000u + nsec / 1000000u;
            Sleep(ms ? ms : 0);
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_sleep") == 0) { Sleep(c->r0 * 1000u); c->r0 = 0; return; }
    if (strcmp(sym, "_sched_yield") == 0) { SwitchToThread(); c->r0 = 0; return; }
    if (strcmp(sym, "_sysctlbyname") == 0) {
        const char *name = gstr(mem, c->r0);
        uint32_t oldp = c->r1, oldlenp = c->r2;
        if (strcmp(name, "hw.machine") == 0) {
            const char *m = "iPad2,1";
            uint32_t len = (uint32_t)strlen(m) + 1u;
            if (oldp) {
                uint32_t avail = oldlenp ? ld4(mem, oldlenp) : len;
                uint32_t cp = (len < avail) ? len : avail;
                if (cp) memcpy(mem + oldp, m, cp);
            }
            if (oldlenp) st4(mem, oldlenp, len);
            c->r0 = 0;
        } else if (strcmp(name, "hw.physmem") == 0 || strcmp(name, "hw.usermem") == 0) {
            if (oldp) st4(mem, oldp, 0x20000000u);
            if (oldlenp) st4(mem, oldlenp, 4u);
            c->r0 = 0;
        } else {
            if (oldlenp) st4(mem, oldlenp, 0u);
            c->r0 = (uint32_t)-1;
        }
        return;
    }
    if (strcmp(sym, "_sysctl") == 0) {
        uint32_t mib = c->r0, namelen = c->r1, oldp = c->r2, oldlenp = c->r3;
        int m0 = (mib && namelen >= 1) ? (int32_t)ld4(mem, mib) : 0;
        int m1 = (mib && namelen >= 2) ? (int32_t)ld4(mem, mib + 4u) : 0;
        if (m0 == 6 /* CTL_HW */ && m1 == 2 /* HW_MACHINE */) {
            const char *m = "iPad2,1";
            uint32_t len = (uint32_t)strlen(m) + 1u;
            if (oldp) memcpy(mem + oldp, m, len);
            if (oldlenp) st4(mem, oldlenp, len);
            c->r0 = 0;
        } else if (m0 == 6 && (m1 == 5 /* HW_PHYSMEM */ || m1 == 24 /* HW_MEMSIZE */)) {
            if (oldp) st4(mem, oldp, 0x20000000u);
            if (oldlenp) st4(mem, oldlenp, 4u);
            c->r0 = 0;
        } else {
            c->r0 = 0;
        }
        return;
    }
    if (strcmp(sym, "_uname") == 0) {
        /* Darwin struct utsname: 5 fields * 256 bytes = 1280 bytes */
        if (c->r0) {
            memset(mem + c->r0, 0, 1280);
            strcpy((char *)(mem + c->r0 + 0),   "Darwin");
            strcpy((char *)(mem + c->r0 + 256), "iPad");
            strcpy((char *)(mem + c->r0 + 512), "11.0.0");
            strcpy((char *)(mem + c->r0 + 768), "Darwin Kernel Version 11.0.0");
            strcpy((char *)(mem + c->r0 + 1024), "iPad2,1");
        }
        c->r0 = 0;
        return;
    }

    /* -------------------- Utility / System / Runtime -------------------- */
    if (strcmp(sym, "___error") == 0) { c->r0 = errno_guest_ptr(); return; }
    if (strcmp(sym, "___assert_rtn") == 0) {
        fprintf(stderr, "GUEST ASSERT: %s (%s:%u): %s\n",
                gstr(mem, c->r0), gstr(mem, c->r1), c->r2, gstr(mem, c->r3));
        exit(1);
    }
    if (strcmp(sym, "_abort") == 0) { fprintf(stderr, "GUEST abort() lr=0x%08x\n", c->lr); exit(1); }
    if (strcmp(sym, "_exit") == 0)  { fprintf(stderr, "GUEST exit(%d)\n", (int32_t)c->r0); exit((int)c->r0); }
    if (strcmp(sym, "___cxa_atexit") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_system") == 0) { c->r0 = (uint32_t)-1; return; }
    if (strcmp(sym, "_rand") == 0)   { g_guest_rand = g_guest_rand * 1103515245u + 12345u; c->r0 = (g_guest_rand >> 16) & 0x7FFFu; return; }
    if (strcmp(sym, "_srand") == 0)  { g_guest_rand = c->r0 ? c->r0 : 1u; return; }
    if (strcmp(sym, "_CC_MD5") == 0) {
        uint8_t out16[16] = {0};
        if (c->r0 || c->r1 == 0) compute_md5(c->r0 ? (mem + c->r0) : NULL, c->r1, out16);
        if (c->r2) memcpy(mem + c->r2, out16, 16);
        c->r0 = c->r2;
        return;
    }
    if (strcmp(sym, "_dlsym") == 0) {
        const char *name = gstr(mem, c->r1);
        uint32_t found = 0;
        for (uint32_t i = 0; i < g_recomp_stub_count; i++) {
            const char *s = g_recomp_stubs[i].sym;
            if (s && (strcmp(s, name) == 0 || (s[0] == '_' && strcmp(s + 1, name) == 0))) {
                found = g_recomp_stubs[i].stub_va;
                break;
            }
        }
        c->r0 = found;
        return;
    }

    /* qsort(base, nel, width, cmp_va) using a nested trampoline */
    if (strcmp(sym, "_qsort") == 0) {
        uint32_t base = c->r0, nel = c->r1, width = c->r2, cmp_va = c->r3;
        if (nel > 1 && width > 0 && cmp_va) {
            uint8_t *piv = (uint8_t *)malloc(width);
            uint32_t piv_va = guest_malloc(mem, width);
            if (piv && piv_va) {
                Cpu cc = *c;
                for (uint32_t gap = nel / 2u; gap > 0; gap /= 2u) {
                    for (uint32_t i = gap; i < nel; i++) {
                        memcpy(piv, mem + base + i * width, width);
                        uint32_t j = i;
                        while (j >= gap) {
                            uint32_t left_va = base + (j - gap) * width;
                            memcpy(mem + piv_va, piv, width);
                            cc.sp = c->sp;
                            cc.r0 = left_va;
                            cc.r1 = piv_va;
                            cc.lr = 0;
                            call_indirect(&cc, mem, cmp_va);
                            if ((int32_t)cc.r0 <= 0) break;
                            memcpy(mem + base + j * width, mem + left_va, width);
                            j -= gap;
                        }
                        memcpy(mem + base + j * width, piv, width);
                    }
                }
            }
            if (piv_va) guest_free(mem, piv_va);
            free(piv);
        }
        return;
    }

    /* setjmp / longjmp */
    if (strcmp(sym, "_setjmp") == 0) {
        if (c->r0) {
            st4(mem, c->r0 + 0u,  c->r4);
            st4(mem, c->r0 + 4u,  c->r5);
            st4(mem, c->r0 + 8u,  c->r6);
            st4(mem, c->r0 + 12u, c->r7);
            st4(mem, c->r0 + 16u, c->r8);
            st4(mem, c->r0 + 20u, c->r9);
            st4(mem, c->r0 + 24u, c->r10);
            st4(mem, c->r0 + 28u, c->r11);
            st4(mem, c->r0 + 32u, c->sp);
            st4(mem, c->r0 + 36u, c->lr);
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_longjmp") == 0) {
        fprintf(stderr, "WARN: guest longjmp(env=0x%08x, val=%u) lr=0x%08x\n", c->r0, c->r1, c->lr);
        return;
    }

    /* -------------------- Pthreads -------------------- */
    if (strcmp(sym, "_pthread_create") == 0) {
        uint32_t tid_ptr = c->r0, entry = c->r2, arg = c->r3;
        EnterCriticalSection(&g_rt_lock);
        int idx = -1;
        for (int i = 0; i < MAX_GTHREADS; i++) {
            if (!g_threads[i].in_use) { idx = i; break; }
        }
        if (idx < 0) { LeaveCriticalSection(&g_rt_lock); c->r0 = 12; return; }
        GuestThread *gt = &g_threads[idx];
        memset(gt, 0, sizeof(*gt));
        gt->in_use = 1;
        gt->id = g_next_tid++;
        gt->entry_va = entry;
        gt->arg_va = arg;
        gt->stack_top = GTHREAD_STACK_BASE + (uint32_t)(idx + 1) * GTHREAD_STACK_SIZE - 0x1000u;
        gt->mem = mem;
        if (tid_ptr) st4(mem, tid_ptr, gt->id);
        gt->hThread = CreateThread(NULL, 0, guest_thread_trampoline, gt, 0, &gt->win_tid);
        LeaveCriticalSection(&g_rt_lock);
        c->r0 = gt->hThread ? 0u : 11u;
        return;
    }
    if (strcmp(sym, "_pthread_join") == 0) {
        GuestThread *gt = find_gthread_by_id(c->r0);
        if (gt && gt->hThread) {
            WaitForSingleObject(gt->hThread, INFINITE);
            if (c->r1) st4(mem, c->r1, gt->retval);
            CloseHandle(gt->hThread);
            gt->hThread = NULL;
            gt->in_use = 0;
            c->r0 = 0;
        } else {
            c->r0 = 3; /* ESRCH */
        }
        return;
    }
    if (strcmp(sym, "_pthread_exit") == 0) {
        GuestThread *gt = find_current_gthread();
        if (gt) gt->retval = c->r0;
        ExitThread(0);
    }
    if (strcmp(sym, "_pthread_self") == 0) {
        GuestThread *gt = find_current_gthread();
        c->r0 = gt ? gt->id : 1u;
        return;
    }
    if (strcmp(sym, "_pthread_cancel") == 0) {
        GuestThread *gt = find_gthread_by_id(c->r0);
        if (gt) { InterlockedExchange(&gt->canceled, 1); c->r0 = 0; }
        else c->r0 = 3;
        return;
    }
    if (strcmp(sym, "_pthread_setcanceltype") == 0) {
        if (c->r1) st4(mem, c->r1, 0u);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_testcancel") == 0) {
        GuestThread *gt = find_current_gthread();
        if (gt && gt->canceled) ExitThread(0);
        return;
    }
    if (strcmp(sym, "_pthread_kill") == 0) {
        GuestThread *gt = find_gthread_by_id(c->r0);
        if (!gt || !gt->hThread) { c->r0 = 3; return; }
        DWORD code = 0;
        GetExitCodeThread(gt->hThread, &code);
        c->r0 = (code == STILL_ACTIVE) ? 0u : 3u;
        return;
    }
    if (strcmp(sym, "_pthread_mutex_init") == 0) {
        get_or_init_mutex(mem, c->r0);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_mutex_destroy") == 0) {
        destroy_gmutex(mem, c->r0);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_mutex_lock") == 0) {
        CRITICAL_SECTION *cs = get_or_init_mutex(mem, c->r0);
        if (cs) EnterCriticalSection(cs);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_mutex_trylock") == 0) {
        CRITICAL_SECTION *cs = get_or_init_mutex(mem, c->r0);
        c->r0 = (cs && TryEnterCriticalSection(cs)) ? 0u : 16u; /* EBUSY */
        return;
    }
    if (strcmp(sym, "_pthread_mutex_unlock") == 0) {
        CRITICAL_SECTION *cs = get_or_init_mutex(mem, c->r0);
        if (cs) LeaveCriticalSection(cs);
        c->r0 = 0;
        return;
    }

    /* -------------------- Sockets (offline deterministic stubs) -------------------- */
    if (strcmp(sym, "_socket") == 0) {
        set_guest_errno(mem, 24);
        c->r0 = (uint32_t)-1;
        return;
    }
    if (strcmp(sym, "_close") == 0) {
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_bind") == 0 || strcmp(sym, "_connect") == 0) {
        set_guest_errno(mem, 61);
        c->r0 = (uint32_t)-1;
        return;
    }
    if (strcmp(sym, "_listen") == 0 || strcmp(sym, "_accept") == 0 ||
        strcmp(sym, "_send") == 0 || strcmp(sym, "_recv") == 0 ||
        strcmp(sym, "_sendto") == 0 || strcmp(sym, "_recvfrom") == 0) {
        c->r0 = (uint32_t)-1;
        return;
    }
    if (strcmp(sym, "_setsockopt") == 0 || strcmp(sym, "_getsockopt") == 0 ||
        strcmp(sym, "_getsockname") == 0 || strcmp(sym, "_fcntl") == 0 || strcmp(sym, "_ioctl") == 0) {
        if (strcmp(sym, "_getsockname") == 0 && c->r1) {
            memset(mem + c->r1, 0, 16);
            mem[c->r1] = 16; mem[c->r1 + 1] = 2;
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_select") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_inet_addr") == 0) { c->r0 = 0xFFFFFFFFu; return; }
    if (strcmp(sym, "_inet_aton") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_inet_ntoa") == 0) {
        static uint32_t ntoa_va = 0;
        if (!ntoa_va) ntoa_va = guest_malloc(mem, 32u);
        if (ntoa_va) snprintf((char *)(mem + ntoa_va), 32, "0.0.0.0");
        c->r0 = ntoa_va;
        return;
    }
    if (strcmp(sym, "_gethostname") == 0) {
        if (c->r0 && c->r1 > 0) snprintf((char *)(mem + c->r0), c->r1, "Asphalt6PC");
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_gethostbyname") == 0 || strcmp(sym, "_getaddrinfo") == 0 ||
        strcmp(sym, "_getifaddrs") == 0) {
        if (strcmp(sym, "_getifaddrs") == 0 && c->r0) st4(mem, c->r0, 0);
        c->r0 = (strcmp(sym, "_getaddrinfo") == 0) ? 8u : 0u;
        return;
    }
    if (strcmp(sym, "_freeaddrinfo") == 0 || strcmp(sym, "_freeifaddrs") == 0) { return; }

    /* -------------------- libstdc++.6: C++ Runtime -------------------- */
    if (strcmp(sym, "___cxa_guard_acquire") == 0) {
        uint32_t va = c->r0;
        if (!va) { c->r0 = 0; return; }
        EnterCriticalSection(&g_rt_lock);
        uint8_t done = mem[va];
        c->r0 = (done == 0) ? 1u : 0u;
        LeaveCriticalSection(&g_rt_lock);
        return;
    }
    if (strcmp(sym, "___cxa_guard_release") == 0) {
        if (c->r0) {
            EnterCriticalSection(&g_rt_lock);
            mem[c->r0] = 1;
            LeaveCriticalSection(&g_rt_lock);
        }
        return;
    }
    if (strcmp(sym, "___cxa_pure_virtual") == 0 || strcmp(sym, "__ZSt9terminatev") == 0 ||
        strcmp(sym, "___cxa_call_unexpected") == 0 || strcmp(sym, "___cxa_rethrow") == 0) {
        fprintf(stderr, "WARN: C++ runtime trap %s (lr=0x%08x)\n", sym, c->lr);
        return;
    }
    if (strcmp(sym, "___cxa_begin_catch") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "___cxa_end_catch") == 0)   { return; }
    if (strcmp(sym, "__ZnamRKSt9nothrow_t") == 0 || strcmp(sym, "__Znam") == 0 || strcmp(sym, "__Znwm") == 0) { c->r0 = guest_malloc(mem, c->r0); return; }
    if (strcmp(sym, "__ZdaPv") == 0 || strcmp(sym, "__ZdlPv") == 0) { guest_free(mem, c->r0); return; }
    if (strcmp(sym, "__ZSt17__throw_bad_allocv") == 0 ||
        strcmp(sym, "__ZSt19__throw_logic_errorPKc") == 0 ||
        strcmp(sym, "__ZSt20__throw_length_errorPKc") == 0 ||
        strcmp(sym, "__ZSt20__throw_out_of_rangePKc") == 0) {
        fprintf(stderr, "WARN: C++ std throw %s (%s) lr=0x%08x\n", sym, gstr(mem, c->r0), c->lr);
        return;
    }
    if (strcmp(sym, "__ZNSaIcEC1Ev") == 0 || strcmp(sym, "__ZNSaIcED1Ev") == 0 ||
        strcmp(sym, "__ZNSt8ios_base4InitC1Ev") == 0 || strcmp(sym, "__ZNSt8ios_base4InitD1Ev") == 0 ||
        strcmp(sym, "__ZNSt9bad_allocD1Ev") == 0) {
        return;
    }

    /* -------------------- libstdc++.6: std::string -------------------- */
    if (strcmp(sym, "__ZNSsC1Ev") == 0) {
        if (c->r0) st4(mem, c->r0, EMPTY_REP_M_P);
        return;
    }
    if (strcmp(sym, "__ZNSsC1EPKcRKSaIcE") == 0) {
        const char *s = gstr(mem, c->r1);
        uint32_t len = (uint32_t)strlen(s);
        if (c->r0) st4(mem, c->r0, gstr_alloc_rep(mem, s, len));
        return;
    }
    if (strcmp(sym, "__ZNSsC1ERKSs") == 0) {
        uint32_t src_mp = gstr_get_mp(mem, c->r1);
        uint32_t len = gstr_get_len(mem, src_mp);
        if (c->r0) st4(mem, c->r0, gstr_alloc_rep(mem, (const char *)(mem + src_mp), len));
        return;
    }
    if (strcmp(sym, "__ZNSsD1Ev") == 0 || strcmp(sym, "__ZNSsD2Ev") == 0) {
        if (c->r0) gstr_dispose_mp(mem, gstr_get_mp(mem, c->r0));
        return;
    }
    if (strcmp(sym, "__ZNSsaSEPKc") == 0) {
        const char *s = gstr(mem, c->r1);
        gstr_assign_bytes(mem, c->r0, s, (uint32_t)strlen(s));
        return;
    }
    if (strcmp(sym, "__ZNSsaSERKSs") == 0 || strcmp(sym, "__ZNSs6assignERKSs") == 0) {
        if (c->r0 != c->r1) {
            uint32_t src_mp = gstr_get_mp(mem, c->r1);
            gstr_assign_bytes(mem, c->r0, (const char *)(mem + src_mp), gstr_get_len(mem, src_mp));
        }
        return;
    }
    if (strcmp(sym, "__ZNSs6assignEPKcm") == 0) {
        gstr_assign_bytes(mem, c->r0, c->r1 ? (const char *)(mem + c->r1) : "", c->r2);
        return;
    }
    if (strcmp(sym, "__ZNSspLEPKc") == 0 || strcmp(sym, "__ZNSs6appendEPKc") == 0) {
        const char *s = gstr(mem, c->r1);
        gstr_append_bytes(mem, c->r0, s, (uint32_t)strlen(s));
        return;
    }
    if (strcmp(sym, "__ZNSs6appendEPKcm") == 0) {
        gstr_append_bytes(mem, c->r0, c->r1 ? (const char *)(mem + c->r1) : "", c->r2);
        return;
    }
    if (strcmp(sym, "__ZNSs6appendERKSs") == 0) {
        uint32_t smp = gstr_get_mp(mem, c->r1);
        gstr_append_bytes(mem, c->r0, (const char *)(mem + smp), gstr_get_len(mem, smp));
        return;
    }
    if (strcmp(sym, "__ZNSs5clearEv") == 0) {
        gstr_assign_bytes(mem, c->r0, "", 0);
        return;
    }
    if (strcmp(sym, "__ZNSs7reserveEm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0);
        uint32_t len = gstr_get_len(mem, mp);
        uint32_t cap = gstr_get_cap(mem, mp);
        if (c->r1 > cap) {
            uint32_t rep = guest_malloc(mem, 12u + c->r1 + 1u);
            if (rep) {
                st4(mem, rep + 0u, len); st4(mem, rep + 4u, c->r1); st4(mem, rep + 8u, 0u);
                if (len) memcpy(mem + rep + 12u, mem + mp, len);
                mem[rep + 12u + len] = '\0';
                gstr_dispose_mp(mem, mp);
                st4(mem, c->r0, rep + 12u);
            }
        }
        return;
    }
    if (strcmp(sym, "__ZNSs7replaceEmmRKSs") == 0) {
        /* replace(this, pos, n1, str&) */
        uint32_t this_va = c->r0, pos = c->r1, n1 = c->r2, s2_va = c->r3;
        uint32_t mp = gstr_get_mp(mem, this_va), len = gstr_get_len(mem, mp);
        uint32_t mp2 = gstr_get_mp(mem, s2_va), len2 = gstr_get_len(mem, mp2);
        if (pos > len) pos = len;
        if (n1 > len - pos) n1 = len - pos;
        uint32_t tail = len - (pos + n1);
        uint32_t nlen = pos + len2 + tail;
        char *buf = (char *)malloc(nlen + 1u);
        if (buf) {
            if (pos) memcpy(buf, mem + mp, pos);
            if (len2) memcpy(buf + pos, mem + mp2, len2);
            if (tail) memcpy(buf + pos + len2, mem + mp + pos + n1, tail);
            buf[nlen] = '\0';
            gstr_assign_bytes(mem, this_va, buf, nlen);
            free(buf);
        }
        c->r0 = this_va;
        return;
    }
    if (strcmp(sym, "__ZNKSs5c_strEv") == 0 || strcmp(sym, "__ZNKSs5beginEv") == 0 || strcmp(sym, "__ZNSs5beginEv") == 0) {
        c->r0 = gstr_get_mp(mem, c->r0);
        return;
    }
    if (strcmp(sym, "__ZNKSs3endEv") == 0 || strcmp(sym, "__ZNSs3endEv") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0);
        c->r0 = mp + gstr_get_len(mem, mp);
        return;
    }
    if (strcmp(sym, "__ZNKSs4sizeEv") == 0 || strcmp(sym, "__ZNKSs6lengthEv") == 0) {
        c->r0 = gstr_get_len(mem, gstr_get_mp(mem, c->r0));
        return;
    }
    if (strcmp(sym, "__ZNKSsixEm") == 0 || strcmp(sym, "__ZNSs2atEm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0);
        c->r0 = mp + c->r1; /* returns reference (char*) */
        return;
    }
    if (strcmp(sym, "__ZNKSs6substrEmm") == 0) {
        /* sret in r0, this in r1, pos in r2, n in r3 */
        uint32_t sret = c->r0, this_va = c->r1, pos = c->r2, n = c->r3;
        uint32_t mp = gstr_get_mp(mem, this_va), len = gstr_get_len(mem, mp);
        if (pos > len) pos = len;
        if (n > len - pos) n = len - pos;
        if (sret) st4(mem, sret, gstr_alloc_rep(mem, (const char *)(mem + mp + pos), n));
        return;
    }
    if (strcmp(sym, "__ZNKSs4findEPKcm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        const char *hay = (const char *)(mem + mp), *ndl = gstr(mem, c->r1);
        uint32_t pos = c->r2;
        if (pos > len) { c->r0 = 0xFFFFFFFFu; return; }
        const char *p = strstr(hay + pos, ndl);
        c->r0 = p ? (uint32_t)(p - hay) : 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs4findERKSsm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        uint32_t nmp = gstr_get_mp(mem, c->r1);
        uint32_t pos = c->r2;
        if (pos > len) { c->r0 = 0xFFFFFFFFu; return; }
        const char *hay = (const char *)(mem + mp);
        const char *p = strstr(hay + pos, (const char *)(mem + nmp));
        c->r0 = p ? (uint32_t)(p - hay) : 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs5rfindEcm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        char target = (char)(c->r1 & 0xFFu);
        uint32_t pos = c->r2;
        if (len == 0) { c->r0 = 0xFFFFFFFFu; return; }
        uint32_t i = (pos < len) ? pos : (len - 1u);
        for (;;) {
            if ((char)mem[mp + i] == target) { c->r0 = i; return; }
            if (i == 0) break;
            i--;
        }
        c->r0 = 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs12find_last_ofEPKcm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        const char *chars = gstr(mem, c->r1);
        uint32_t pos = c->r2;
        if (len == 0) { c->r0 = 0xFFFFFFFFu; return; }
        uint32_t i = (pos < len) ? pos : (len - 1u);
        for (;;) {
            if (strchr(chars, (int)(unsigned char)mem[mp + i])) { c->r0 = i; return; }
            if (i == 0) break;
            i--;
        }
        c->r0 = 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs7compareEPKc") == 0) {
        c->r0 = (uint32_t)strcmp((const char *)(mem + gstr_get_mp(mem, c->r0)), gstr(mem, c->r1));
        return;
    }
    if (strcmp(sym, "__ZNKSs7compareERKSs") == 0) {
        c->r0 = (uint32_t)strcmp((const char *)(mem + gstr_get_mp(mem, c->r0)),
                                 (const char *)(mem + gstr_get_mp(mem, c->r1)));
        return;
    }
    if (strcmp(sym, "__ZNKSs7compareEmmRKSs") == 0) {
        uint32_t mp1 = gstr_get_mp(mem, c->r0), l1 = gstr_get_len(mem, mp1);
        uint32_t pos = c->r1, n1 = c->r2, mp2 = gstr_get_mp(mem, c->r3), l2 = gstr_get_len(mem, mp2);
        if (pos > l1) pos = l1;
        if (n1 > l1 - pos) n1 = l1 - pos;
        uint32_t m = n1 < l2 ? n1 : l2;
        int r = m ? memcmp(mem + mp1 + pos, mem + mp2, m) : 0;
        if (r == 0) r = (n1 < l2) ? -1 : ((n1 > l2) ? 1 : 0);
        c->r0 = (uint32_t)r;
        return;
    }

    /* -------------------- libstdc++.6: RB-tree & List -------------------- */
    if (strcmp(sym, "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base") == 0 ||
        strcmp(sym, "__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base") == 0) {
        c->r0 = rb_increment(mem, c->r0);
        return;
    }
    if (strcmp(sym, "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base") == 0) {
        c->r0 = rb_decrement(mem, c->r0);
        return;
    }
    if (strcmp(sym, "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_") == 0) {
        rb_insert_and_rebalance(mem, (int)(c->r0 & 1u), c->r1, c->r2, c->r3);
        return;
    }
    if (strcmp(sym, "__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_") == 0) {
        c->r0 = rb_rebalance_for_erase(mem, c->r0, c->r1);
        return;
    }
    if (strcmp(sym, "__ZNSt15_List_node_base4hookEPS_") == 0) {
        /* node->hook(position): inserts node before position (+0 next, +4 prev) */
        uint32_t node = c->r0, pos = c->r1;
        uint32_t prev = ld4(mem, pos + 4u);
        st4(mem, node + 0u, pos);
        st4(mem, node + 4u, prev);
        st4(mem, prev + 0u, node);
        st4(mem, pos + 4u, node);
        return;
    }
    if (strcmp(sym, "__ZNSt15_List_node_base6unhookEv") == 0) {
        uint32_t node = c->r0;
        uint32_t next = ld4(mem, node + 0u), prev = ld4(mem, node + 4u);
        st4(mem, prev + 0u, next);
        st4(mem, next + 4u, prev);
        return;
    }
    if (strcmp(sym, "__ZNSt15_List_node_base8transferEPS_S0_") == 0) {
        /* pos->transfer(first, last): moves [first, last) before pos */
        uint32_t pos = c->r0, first = c->r1, last = c->r2;
        if (pos != last) {
            uint32_t tmp = ld4(mem, last + 4u);
            st4(mem, ld4(mem, last + 4u) + 0u, pos);
            st4(mem, ld4(mem, first + 4u) + 0u, last);
            st4(mem, ld4(mem, pos + 4u) + 0u, first);
            st4(mem, last + 4u, ld4(mem, first + 4u));
            st4(mem, first + 4u, ld4(mem, pos + 4u));
            st4(mem, pos + 4u, tmp);
        }
        return;
    }

    /* -------------------- libstdc++.6: Streams & Streambuf -------------------- */
    if (strcmp(sym, "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode") == 0) {
        stream_create(c->r0, c->r0);
        return;
    }
    if (strcmp(sym, "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode") == 0) {
        stream_create(c->r0, c->r0 + 8u);
        return;
    }
    if (strcmp(sym, "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED1Ev") == 0 ||
        strcmp(sym, "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED1Ev") == 0) {
        stream_destroy(c->r0);
        return;
    }
    if (strcmp(sym, "__ZNKSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE3strEv") == 0) {
        GuestStreamSlot *st = stream_get(c->r1, 0);
        uint32_t sret = c->r0;
        if (sret) {
            st4(mem, sret, (st && st->buf && st->len) ? gstr_alloc_rep(mem, st->buf, (uint32_t)st->len) : EMPTY_REP_M_P);
        }
        return;
    }
    if (strcmp(sym, "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE3strERKSs") == 0) {
        GuestStreamSlot *st = stream_get(c->r0, 1);
        if (st) { st->len = 0; if (st->buf) st->buf[0] = '\0'; }
        uint32_t mp = gstr_get_mp(mem, c->r1);
        stream_append(c, mem, c->r0, (const char *)(mem + mp), gstr_get_len(mem, mp));
        return;
    }
    if (strcmp(sym, "__ZNKSt18basic_stringstreamIcSt11char_traitsIcESaIcEE3strEv") == 0) {
        GuestStreamSlot *st = stream_get(c->r1, 0);
        uint32_t sret = c->r0;
        if (sret) {
            st4(mem, sret, (st && st->buf && st->len) ? gstr_alloc_rep(mem, st->buf, (uint32_t)st->len) : EMPTY_REP_M_P);
        }
        return;
    }
    if (strcmp(sym, "__ZNSolsEf") == 0) {
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "%g", (double)u32_to_f32(c->r1));
        if (n > 0) stream_append(c, mem, c->r0, buf, (size_t)n);
        return;
    }
    if (strcmp(sym, "__ZNSolsEi") == 0) {
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "%d", (int32_t)c->r1);
        if (n > 0) stream_append(c, mem, c->r0, buf, (size_t)n);
        return;
    }
    if (strcmp(sym, "__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKc") == 0) {
        const char *s = gstr(mem, c->r1);
        stream_append(c, mem, c->r0, s, strlen(s));
        return;
    }
    if (strcmp(sym, "__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_c") == 0) {
        char ch = (char)(c->r1 & 0xFFu);
        stream_append(c, mem, c->r0, &ch, 1);
        return;
    }
    if (strcmp(sym, "__ZNSo5flushEv") == 0) { return; }

    /* streambuf & ios base constructors/accessors (0x04..0x18 buffer pointers inside 28 bytes) */
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEEC2Ev") == 0) {
        if (c->r0) {
            ios_buf_unregister_sb(c->r0);
            memset(mem + c->r0 + 4u, 0, 24u);
        }
        return;
    }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEED2Ev") == 0) {
        if (c->r0) {
            ios_buf_unregister_sb(c->r0);
            memset(mem + c->r0 + 4u, 0, 24u);
        }
        return;
    }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE5ebackEv") == 0) { c->r0 = ld4(mem, c->r0 + 4u); return; }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE4gptrEv") == 0)  { c->r0 = ld4(mem, c->r0 + 8u); return; }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE5egptrEv") == 0) { c->r0 = ld4(mem, c->r0 + 12u); return; }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE5pbaseEv") == 0) { c->r0 = ld4(mem, c->r0 + 16u); return; }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE4pptrEv") == 0)  { c->r0 = ld4(mem, c->r0 + 20u); return; }
    if (strcmp(sym, "__ZNKSt15basic_streambufIcSt11char_traitsIcEE5epptrEv") == 0) { c->r0 = ld4(mem, c->r0 + 24u); return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE4setgEPcS3_S3_") == 0) {
        st4(mem, c->r0 + 4u, c->r1); st4(mem, c->r0 + 8u, c->r2); st4(mem, c->r0 + 12u, c->r3); return;
    }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE4setpEPcS3_") == 0) {
        st4(mem, c->r0 + 16u, c->r1); st4(mem, c->r0 + 20u, c->r1); st4(mem, c->r0 + 24u, c->r2); return;
    }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE5gbumpEi") == 0) {
        st4(mem, c->r0 + 8u, ld4(mem, c->r0 + 8u) + (uint32_t)(int32_t)c->r1); return;
    }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE5pbumpEi") == 0) {
        st4(mem, c->r0 + 20u, ld4(mem, c->r0 + 20u) + (uint32_t)(int32_t)c->r1); return;
    }
    if (strcmp(sym, "__ZNSt9basic_iosIcSt11char_traitsIcEEC2Ev") == 0) {
        ios_buf_unregister_ios(c->r0);
        return;
    }
    if (strcmp(sym, "__ZNSt9basic_iosIcSt11char_traitsIcEED2Ev") == 0) {
        ios_buf_unregister_ios(c->r0);
        return;
    }
    if (strcmp(sym, "__ZNSt9basic_iosIcSt11char_traitsIcEE4initEPSt15basic_streambufIcS1_E") == 0) {
        ios_buf_register(c->r0, c->r1);
        return;
    }
    if (strcmp(sym, "__ZNSdC2Ev") == 0 || strcmp(sym, "__ZNSdD2Ev") == 0) {
        return;
    }

    /* -------------------- Asphalt 6 additions: libc / math / libstdc++ gaps -------------------- */
    if (strcmp(sym, "_realloc") == 0) { c->r0 = guest_realloc(mem, c->r0, c->r1); return; }
    if (strcmp(sym, "_strdup") == 0) { c->r0 = guest_strdup(mem, gstr(mem, c->r0)); return; }
    if (strcmp(sym, "_atol") == 0) { c->r0 = (uint32_t)strtol(gstr(mem, c->r0), NULL, 10); return; }
    if (strcmp(sym, "_clock") == 0) { c->r0 = (uint32_t)clock(); return; }
    if (strcmp(sym, "_div") == 0) {
        int32_t a = (int32_t)c->r0, b = (int32_t)c->r1;
        if (b == 0) { c->r0 = 0; c->r1 = 0; }
        else { c->r0 = (uint32_t)(a / b); c->r1 = (uint32_t)(a % b); }
        return;
    }
    if (strcmp(sym, "_fmax") == 0) { cpu_ret_f64(c, fmax(cpu_arg_f64(c, 0), cpu_arg_f64(c, 1))); return; }
    if (strcmp(sym, "_fmin") == 0) { cpu_ret_f64(c, fmin(cpu_arg_f64(c, 0), cpu_arg_f64(c, 1))); return; }
    if (strcmp(sym, "_log2") == 0) { cpu_ret_f64(c, log2(cpu_arg_f64(c, 0))); return; }
    if (strcmp(sym, "_asinf") == 0) { c->r0 = f32_to_u32(asinf(u32_to_f32(c->r0))); return; }
    if (strcmp(sym, "___floatundisf") == 0) {
        uint64_t a = (uint64_t)c->r0 | ((uint64_t)c->r1 << 32);
        c->r0 = f32_to_u32((float)a);
        return;
    }
    if (strcmp(sym, "___strcpy_chk") == 0) { if (c->r0 && c->r1) strcpy((char *)(mem + c->r0), gstr(mem, c->r1)); c->r0 = c->r0; return; }
    if (strcmp(sym, "___toupper") == 0) { c->r0 = (uint32_t)toupper((int)c->r0); return; }
    if (strcmp(sym, "_vsnprintf") == 0) {
        char *out = c->r0 ? (char *)(mem + c->r0) : NULL;
        size_t cap = c->r1;
        const char *fmt = gstr(mem, c->r2);
        FlexVa fv; memset(&fv, 0, sizeof(fv));
        fv.use_mem_ap = 1; fv.mem = mem; fv.ap_guest = c->r3; fv.word_off = 0;
        c->r0 = (uint32_t)flex_vsnprintf(out, cap, fmt, &fv, mem);
        return;
    }
    if (strcmp(sym, "_localtime") == 0) {
        static uint32_t g_ltm_va = 0;
        if (!g_ltm_va) g_ltm_va = guest_malloc(mem, 64u);
        time_t t = c->r0 ? (time_t)(int32_t)ld4(mem, c->r0) : time(NULL);
        struct tm tmv; localtime_s(&tmv, &t);
        if (g_ltm_va) {
            st4(mem, g_ltm_va + 0u, (uint32_t)tmv.tm_sec);
            st4(mem, g_ltm_va + 4u, (uint32_t)tmv.tm_min);
            st4(mem, g_ltm_va + 8u, (uint32_t)tmv.tm_hour);
            st4(mem, g_ltm_va + 12u, (uint32_t)tmv.tm_mday);
            st4(mem, g_ltm_va + 16u, (uint32_t)tmv.tm_mon);
            st4(mem, g_ltm_va + 20u, (uint32_t)tmv.tm_year);
            st4(mem, g_ltm_va + 24u, (uint32_t)tmv.tm_wday);
            st4(mem, g_ltm_va + 28u, (uint32_t)tmv.tm_yday);
            st4(mem, g_ltm_va + 32u, (uint32_t)tmv.tm_isdst);
            st4(mem, g_ltm_va + 36u, 0u);
            st4(mem, g_ltm_va + 40u, 0u);
        }
        c->r0 = g_ltm_va;
        return;
    }
    if (strcmp(sym, "_perror") == 0) { return; }
    if (strcmp(sym, "_strerror_r") == 0) {
        int err = (int)c->r0; char *buf = c->r1 ? (char *)(mem + c->r1) : NULL; size_t cap = c->r2;
        if (buf && cap) {
            char tmp[128]; strerror_s(tmp, sizeof(tmp), err);
            strncpy(buf, tmp, cap - 1); buf[cap - 1] = '\0';
        }
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_CFAllocatorGetDefault") == 0) { c->r0 = 0x11110001u; return; }
    if (strcmp(sym, "_CFRunLoopGetCurrent") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "_NSHomeDirectory") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, "/var/mobile/Applications/Asphalt6HD"); return; }
    if (strcmp(sym, "_gethostbyaddr") == 0 || strcmp(sym, "_getnameinfo") == 0) { c->r0 = (strcmp(sym, "_getnameinfo") == 0) ? 8u : 0u; return; }
    if (strcmp(sym, "_pthread_cond_init") == 0) {
        GuestCondSlot *g = get_or_init_gcond(mem, c->r0);
        if (g) InitializeConditionVariable(&g->cv);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_cond_destroy") == 0) {
        ensure_init();
        EnterCriticalSection(&g_cond_cs);
        if (c->r0) {
            uint32_t val = ld4(mem, c->r0);
            if ((val & 0xFFFF0000u) == COND_MAGIC) {
                uint32_t idx = val & 0xFFFFu;
                if (idx < MAX_GCONDS) g_conds[idx].used = 0;
                st4(mem, c->r0, 0u);
            }
        }
        LeaveCriticalSection(&g_cond_cs);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_cond_signal") == 0) {
        GuestCondSlot *g = get_or_init_gcond(mem, c->r0);
        if (g) WakeConditionVariable(&g->cv);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_cond_broadcast") == 0) {
        GuestCondSlot *g = get_or_init_gcond(mem, c->r0);
        if (g) WakeAllConditionVariable(&g->cv);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_cond_wait") == 0) {
        GuestCondSlot *g = get_or_init_gcond(mem, c->r0);
        CRITICAL_SECTION *cs = get_or_init_mutex(mem, c->r1);
        if (g && cs) SleepConditionVariableCS(&g->cv, cs, INFINITE);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_pthread_cond_timedwait") == 0) {
        GuestCondSlot *g = get_or_init_gcond(mem, c->r0);
        CRITICAL_SECTION *cs = get_or_init_mutex(mem, c->r1);
        DWORD wait_ms = 1;
        if (c->r2) {
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            double up = (double)(now.QuadPart - g_qpc_start.QuadPart) / (double)g_qpc_freq.QuadPart;
            int64_t sec = 0; int32_t nsec = 0;
            if (ld4(mem, c->r2 + 0) == 0 && ld4(mem, c->r2 + 4) != 0) {
                /* 64-bit tv_sec (little-endian) */
                sec = (int64_t)((uint64_t)ld4(mem, c->r2) | ((uint64_t)ld4(mem, c->r2 + 4) << 32));
                nsec = (int32_t)ld4(mem, c->r2 + 8);
            } else {
                sec = (int64_t)(int32_t)ld4(mem, c->r2);
                nsec = (int32_t)ld4(mem, c->r2 + 4);
            }
            double guest_now = 1700000000.0 + up;
            double target = (double)sec + (double)nsec / 1e9;
            double dms = (target - guest_now) * 1000.0;
            if (dms <= 0.0) { c->r0 = 60u; return; }
            if (dms > 5000.0) dms = 5000.0;
            wait_ms = (DWORD)dms;
            if (wait_ms == 0) wait_ms = 1;
        }
        BOOL ok = (g && cs) ? SleepConditionVariableCS(&g->cv, cs, wait_ms) : 0;
        c->r0 = ok ? 0u : 60u;
        return;
    }
    if (strcmp(sym, "_pthread_attr_init") == 0 || strcmp(sym, "_pthread_attr_destroy") == 0 ||
        strcmp(sym, "_pthread_attr_setdetachstate") == 0 ||
        strcmp(sym, "_pthread_detach") == 0 || strcmp(sym, "_pthread_getschedparam") == 0 ||
        strcmp(sym, "_pthread_setschedparam") == 0 || strcmp(sym, "_pthread_mutexattr_init") == 0 ||
        strcmp(sym, "_pthread_mutexattr_destroy") == 0 || strcmp(sym, "_pthread_mutexattr_settype") == 0) {
        if (strcmp(sym, "_pthread_getschedparam") == 0 && c->r2) st4(mem, c->r2, 0u);
        if (strcmp(sym, "_pthread_attr_init") == 0 && c->r0) memset(mem + c->r0, 0, 24u);
        c->r0 = 0;
        return;
    }
    if (strcmp(sym, "_sched_get_priority_max") == 0) { c->r0 = 63u; return; }
    if (strcmp(sym, "_sched_get_priority_min") == 0) { c->r0 = 1u; return; }

    if (strcmp(sym, "___cxa_guard_abort") == 0) { return; }
    if (strcmp(sym, "__ZNSs4_Rep9_S_createEmmRKSaIcE") == 0) {
        /* std::string::_Rep::_S_create(capacity, old_capacity, alloc) returns the
           _Rep* base (data follows at +12), as used by guest _S_construct. */
        uint32_t cap = c->r0;
        uint32_t rep = guest_malloc(mem, 12u + (cap ? cap : 15u) + 1u);
        if (rep) {
            st4(mem, rep + 0u, 0u); st4(mem, rep + 4u, cap ? cap : 15u); st4(mem, rep + 8u, 0u);
            mem[rep + 12u] = '\0';
        }
        c->r0 = rep;
        return;
    }
    if (strcmp(sym, "__ZNSs4_Rep10_M_destroyERKSaIcE") == 0) {
        /* Member function: r0 is the _Rep* base (data - 12). */
        if (c->r0) {
            uint32_t rep = c->r0;
            if (rep != GUEST_EMPTY_STR_REP_VA && ld4(mem, rep) != 0xFFFFFFFFu) guest_free(mem, rep);
        }
        return;
    }
    if (strcmp(sym, "__ZNSs12_M_leak_hardEv") == 0) { return; }
    if (strcmp(sym, "__ZNSsC1ERKSsmm") == 0) {
        uint32_t dst = c->r0, src = c->r1, pos = c->r2, n = c->r3;
        uint32_t smp = gstr_get_mp(mem, src), slen = gstr_get_len(mem, smp);
        if (pos > slen) pos = slen;
        if (n > slen - pos) n = slen - pos;
        if (dst) st4(mem, dst, gstr_alloc_rep(mem, (const char *)(mem + smp + pos), n));
        return;
    }
    if (strcmp(sym, "__ZNSs7replaceEmmPKcm") == 0) {
        uint32_t this_va = c->r0, pos = c->r1, n1 = c->r2;
        uint32_t src_va = ld4(mem, c->sp + 0u), n2 = ld4(mem, c->sp + 4u);
        uint32_t mp = gstr_get_mp(mem, this_va), len = gstr_get_len(mem, mp);
        if (pos > len) pos = len;
        if (n1 > len - pos) n1 = len - pos;
        uint32_t tail = len - (pos + n1);
        uint32_t nlen = pos + n2 + tail;
        char *buf = (char *)malloc(nlen + 1u);
        if (buf) {
            if (pos) memcpy(buf, mem + mp, pos);
            if (n2 && src_va) memcpy(buf + pos, mem + src_va, n2);
            if (tail) memcpy(buf + pos + n2, mem + mp + pos + n1, tail);
            buf[nlen] = '\0';
            gstr_assign_bytes(mem, this_va, buf, nlen);
            free(buf);
        }
        c->r0 = this_va;
        return;
    }
    if (strcmp(sym, "__ZNKSs4findEPKcmm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        const char *hay = (const char *)(mem + mp), *ndl = gstr(mem, c->r1);
        uint32_t pos = c->r2, nlen = c->r3 ? c->r3 : (uint32_t)strlen(ndl);
        if (pos > len || nlen > len - pos) { c->r0 = 0xFFFFFFFFu; return; }
        const char *p = NULL;
        if (nlen == 0) p = hay + pos;
        else for (uint32_t i = pos; i + nlen <= len; i++) { if (memcmp(hay + i, ndl, nlen) == 0) { p = hay + i; break; } }
        c->r0 = p ? (uint32_t)(p - hay) : 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs4findEcm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        char target = (char)(c->r1 & 0xFFu); uint32_t pos = c->r2;
        if (pos >= len) { c->r0 = 0xFFFFFFFFu; return; }
        const char *p = memchr(mem + mp + pos, (unsigned char)target, len - pos);
        c->r0 = p ? (uint32_t)(p - (const char *)(mem + mp)) : 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNKSs12find_last_ofEPKcmm") == 0) {
        uint32_t mp = gstr_get_mp(mem, c->r0), len = gstr_get_len(mem, mp);
        const char *chars = gstr(mem, c->r1); uint32_t pos = c->r2; uint32_t n = c->r3;
        if (len == 0) { c->r0 = 0xFFFFFFFFu; return; }
        if (pos >= len) pos = len - 1u;
        for (int32_t i = (int32_t)pos; i >= 0; i--) {
            if (strchr(chars, (int)(unsigned char)mem[mp + (uint32_t)i])) { c->r0 = (uint32_t)i; return; }
        }
        c->r0 = 0xFFFFFFFFu;
        return;
    }
    if (strcmp(sym, "__ZNSt6localeC1Ev") == 0 || strcmp(sym, "__ZNSt6localeD1Ev") == 0 ||
        strcmp(sym, "__ZNSt8ios_baseC2Ev") == 0 || strcmp(sym, "__ZNSt8ios_baseD2Ev") == 0) {
        if (c->r0 && (strcmp(sym, "__ZNSt8ios_baseC2Ev") == 0)) memset(mem + c->r0, 0, 16u);
        return;
    }
    if (strcmp(sym, "__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc") == 0) { c->r0 = c->r1 & 0xFFu; return; }
    if (strcmp(sym, "__ZNSo9_M_insertIdEERSoT_") == 0 || strcmp(sym, "__ZNSo9_M_insertImEERSoT_") == 0) {
        char buf[64];
        int n;
        if (strcmp(sym, "__ZNSo9_M_insertIdEERSoT_") == 0) n = snprintf(buf, sizeof(buf), "%g", u64_to_f64((uint64_t)c->r2 | ((uint64_t)c->r3 << 32)));
        else n = snprintf(buf, sizeof(buf), "%lu", (unsigned long)c->r1);
        if (n > 0) stream_append(c, mem, c->r0, buf, (size_t)n);
        c->r0 = c->r0;
        return;
    }
    if (strcmp(sym, "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i") == 0) {
        if (c->r1 && c->r2 > 0) stream_append(c, mem, c->r0, (const char *)(mem + c->r1), (size_t)c->r2);
        c->r0 = c->r0;
        return;
    }
    if (strcmp(sym, "__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv") == 0) {
        uint32_t sret = c->r0, this_va = c->r1;
        uint32_t sb = this_va ? this_va : 0;
        uint32_t pbase = sb ? ld4(mem, sb + 16u) : 0, pptr = sb ? ld4(mem, sb + 20u) : 0;
        if (sret) {
            if (pbase && pptr && pptr >= pbase) st4(mem, sret, gstr_alloc_rep(mem, (const char *)(mem + pbase), pptr - pbase));
            else st4(mem, sret, EMPTY_REP_M_P);
        }
        return;
    }
    if (strcmp(sym, "__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE7_M_syncEPcmm") == 0) {
        return;
    }
    if (strcmp(sym, "__ZNSt15_List_node_base4swapERS_S0_") == 0) {
        uint32_t a = c->r0, b = c->r1;
        if (a && b && a != b) {
            uint32_t an = ld4(mem, a), ap = ld4(mem, a + 4u);
            uint32_t bn = ld4(mem, b), bp = ld4(mem, b + 4u);
            st4(mem, a, bn); st4(mem, a + 4u, bp);
            st4(mem, b, an); st4(mem, b + 4u, ap);
            if (bn) st4(mem, bn + 4u, a); if (bp) st4(mem, bp, a);
            if (an) st4(mem, an + 4u, b); if (ap) st4(mem, ap, b);
        }
        return;
    }

    fprintf(stderr, "FATAL: unhandled import stub '%s' (%s) at stub_va=0x%08x lr=0x%08x\n",
            sym, (stub && stub->dylib) ? stub->dylib : "?", stub ? stub->stub_va : 0u, c->lr);
    exit(1);
}

void imports_dispatch_sentinel(Cpu *c, uint8_t *mem, uint32_t sentinel_va, const char *name) {
    (void)sentinel_va;
    const char *sym = name ? name : "";
    if (gl_win32_dispatch(c, mem, sym)) return;
    if (audio_win32_dispatch(c, mem, sym)) return;
    if (objc_rt_dispatch(c, mem, sym)) return;
    if (strcmp(sym, "__ZnamRKSt9nothrow_t") == 0 || strcmp(sym, "__Znam") == 0 || strcmp(sym, "__Znwm") == 0) { c->r0 = guest_malloc(mem, c->r0); return; }
    if (strcmp(sym, "__ZdaPv") == 0 || strcmp(sym, "__ZdlPv") == 0) { guest_free(mem, c->r0); return; }
    if (strcmp(sym, "___cxa_pure_virtual") == 0) {
        fprintf(stderr, "WARN: sentinel ___cxa_pure_virtual lr=0x%08x\n", c->lr);
        return;
    }
    if (strcmp(sym, "_ABPersonComparePeopleByName") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE4syncEv") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE5imbueERKSt6locale") == 0) { return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE5uflowEv") == 0) { c->r0 = (uint32_t)-1; return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsgetnEPci") == 0) { c->r0 = 0; return; }
    if (strcmp(sym, "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsputnEPKci") == 0) {
        c->r0 = streambuf_sputn_guest(c, mem, c->r0, gstr(mem, c->r1), (size_t)c->r2);
        return;
    }
    if (strstr(sym, "D0Ev") != NULL) {
        /* Deleting destructor sentinel -> no-op / free */
        return;
    }
    if (strstr(sym, "D1Ev") != NULL) { return; }
    if (strcmp(sym, "___gxx_personality_sj0") == 0 ||
        strcmp(sym, "___objc_personality_v0") == 0 ||
        strcmp(sym, "dyld_stub_binder") == 0) {
        c->r0 = 0;
        return;
    }
    fprintf(stderr, "FATAL: unhandled sentinel 0x%08x (%s) lr=0x%08x\n", sentinel_va, sym, c->lr);
    exit(1);
}
