#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "runtime/cpu.h"
#include "runtime/mem.h"
#include "runtime/alloc.h"
#include "runtime/vfs.h"
#include "runtime/objc_runtime.h"
#include "build/gen/guest_imports.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dispatch_init(void);

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg, ...) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL: " msg "\n", ##__VA_ARGS__); } \
} while (0)

/* Map import symbol to its stub VA using imports/dispatch table via a small lookup or stub VAs from table? */
typedef struct { uint32_t stub_va; uint32_t target_va; uint8_t kind; const char *sym; const char *dylib; } RecompStubEntry;
extern const RecompStubEntry g_recomp_stubs[];
extern const uint32_t g_recomp_stub_count;

static uint32_t find_stub(const char *sym) {
    for (uint32_t i = 0; i < g_recomp_stub_count; i++) {
        if (g_recomp_stubs[i].sym && strcmp(g_recomp_stubs[i].sym, sym) == 0) {
            return g_recomp_stubs[i].stub_va;
        }
    }
    return 0;
}

static void reset_cpu(Cpu *c) {
    memset(c, 0, sizeof(*c));
    c->sp = 0x1FFE0000u;
}

int main(int argc, char **argv) {
    const char *root = (argc > 1) ? argv[1] : ".";
    char guest_path[512];
    snprintf(guest_path, sizeof(guest_path), "%s/build/guest.bin", root);

    uint8_t *mem = (uint8_t *)VirtualAlloc(NULL, GUEST_MEM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    FILE *fp = fopen(guest_path, "rb");
    if (!mem || !fp) { fprintf(stderr, "init failed\n"); return 1; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    size_t got = fread(mem, 1, (size_t)sz, fp);
    fclose(fp);
    CHECK(got == (size_t)sz, "load guest.bin");

    dispatch_init();
    guest_alloc_init(mem);
    vfs_init(root, mem, GUEST_STDERR_PTR_VA);
    objc_rt_init(mem);

    Cpu c;
    /* Run all 259 ctors first */
    for (uint32_t i = 0; i < GUEST_MOD_INIT_COUNT; i++) {
        reset_cpu(&c);
        call_target(&c, mem, g_mod_init_addrs[i]);
    }
    g_pass++;

    /* 1. Test VFP / NEON helpers */
    reset_cpu(&c);
    uint64_t a = ((uint64_t)f32_to_u32(2.5f)) | ((uint64_t)f32_to_u32(-3.0f) << 32);
    uint64_t b = ((uint64_t)f32_to_u32(4.0f)) | ((uint64_t)f32_to_u32(5.0f) << 32);
    uint64_t prod = vec_f32_mul(a, b);
    CHECK(fabsf(u32_to_f32((uint32_t)prod) - 10.0f) < 1e-5f, "vec_f32_mul lane 0");
    CHECK(fabsf(u32_to_f32((uint32_t)(prod >> 32)) - (-15.0f)) < 1e-5f, "vec_f32_mul lane 1");
    uint64_t sum = vec_f32_add(a, b);
    CHECK(fabsf(u32_to_f32((uint32_t)sum) - 6.5f) < 1e-5f, "vec_f32_add lane 0");
    c.vfp.f64[16] = 123.456;
    CHECK(fabs(c.vfp.f64[16] - 123.456) < 1e-9, "vfp d16 aliasing");

    /* 2. Test lifted game function: __Z13IsOrthoNormalRK4mat3 (0x0009fc18) - 3 x 4-float padded columns (48B) */
    uint32_t mat_va = guest_malloc(mem, 48u);
    float id3[12] = {1,0,0,0,  0,1,0,0,  0,0,1,0};
    for (int i = 0; i < 12; i++) st4(mem, mat_va + i*4u, f32_to_u32(id3[i]));
    reset_cpu(&c); c.r0 = mat_va;
    call_target(&c, mem, 0x0009fc18u);
    CHECK(c.r0 == 1u, "IsOrthoNormal(I) -> 1 (got %u)", c.r0);

    float rot90[12] = {0,-1,0,0,  1,0,0,0,  0,0,1,0};
    for (int i = 0; i < 12; i++) st4(mem, mat_va + i*4u, f32_to_u32(rot90[i]));
    reset_cpu(&c); c.r0 = mat_va;
    call_target(&c, mem, 0x0009fc18u);
    CHECK(c.r0 == 1u, "IsOrthoNormal(Rot90) -> 1 (got %u)", c.r0);

    float scaled[12] = {2,0,0,0,  0,1,0,0,  0,0,1,0};
    for (int i = 0; i < 12; i++) st4(mem, mat_va + i*4u, f32_to_u32(scaled[i]));
    reset_cpu(&c); c.r0 = mat_va;
    call_target(&c, mem, 0x0009fc18u);
    CHECK(c.r0 == 0u, "IsOrthoNormal(Scale2) -> 0 (got %u)", c.r0);

    /* 3. Test softfp math stubs (float + double alignment) */
    reset_cpu(&c); c.r0 = f32_to_u32(1.0f);
    call_import(&c, mem, find_stub("_sinf"));
    CHECK(fabsf(u32_to_f32(c.r0) - sinf(1.0f)) < 1e-6f, "_sinf(1.0f)");

    reset_cpu(&c);
    uint64_t b2 = f64_to_u64(2.0), b3 = f64_to_u64(10.0);
    c.r0 = (uint32_t)b2; c.r1 = (uint32_t)(b2 >> 32);
    c.r2 = (uint32_t)b3; c.r3 = (uint32_t)(b3 >> 32);
    call_import(&c, mem, find_stub("_pow"));
    double p_res = u64_to_f64((uint64_t)c.r0 | ((uint64_t)c.r1 << 32));
    CHECK(fabs(p_res - 1024.0) < 1e-9, "_pow(2.0, 10.0) -> %f", p_res);

    /* 4. Test printf / snprintf with 8-byte double arg after 3 words (r3 skip) + sscanf %lf/%f */
    uint32_t buf_va = guest_malloc(mem, 256u);
    uint32_t fmt_va = guest_strdup(mem, "%s:%d:%.2f");
    uint32_t sarg_va = guest_strdup(mem, "FF");
    double fv = 3.25;
    uint64_t fvb = f64_to_u64(fv);
    reset_cpu(&c);
    c.r0 = buf_va; c.r1 = 256u; c.r2 = fmt_va; c.r3 = sarg_va;
    st4(mem, c.sp + 0u, 7u);
    /* stack offset +4 is NOT 8-byte aligned in stack-relative? AAPCS aligns sp+8! */
    st4(mem, c.sp + 8u, (uint32_t)fvb);
    st4(mem, c.sp + 12u, (uint32_t)(fvb >> 32));
    call_import(&c, mem, find_stub("_snprintf"));
    CHECK(strcmp((char *)(mem + buf_va), "FF:7:3.25") == 0, "snprintf='%s'", (char *)(mem + buf_va));

    uint32_t sf_out = guest_malloc(mem, 4u);
    uint32_t sd_out = guest_malloc(mem, 8u);
    uint32_t sfmt = guest_strdup(mem, "%f %lf");
    uint32_t ssrc = guest_strdup(mem, "1.5 2.75");
    reset_cpu(&c);
    c.r0 = ssrc; c.r1 = sfmt; c.r2 = sf_out; c.r3 = sd_out;
    call_import(&c, mem, find_stub("_sscanf"));
    CHECK(c.r0 == 2u, "sscanf matched=%u", c.r0);
    CHECK(fabsf(u32_to_f32(ld4(mem, sf_out)) - 1.5f) < 1e-5f, "sscanf float");
    CHECK(fabs(u64_to_f64(ld8(mem, sd_out)) - 2.75) < 1e-9, "sscanf double");

    /* 5. Test std::string + ostringstream */
    uint32_t str_va = guest_malloc(mem, 4u);
    uint32_t str2_va = guest_malloc(mem, 4u);
    reset_cpu(&c); c.r0 = str_va; c.r1 = guest_strdup(mem, "hello"); c.r2 = 0;
    call_import(&c, mem, find_stub("__ZNSsC1EPKcRKSaIcE"));
    reset_cpu(&c); c.r0 = str_va; c.r1 = guest_strdup(mem, "_world");
    call_import(&c, mem, find_stub("__ZNSspLEPKc"));
    reset_cpu(&c); c.r0 = str_va;
    call_import(&c, mem, find_stub("__ZNKSs5c_strEv"));
    CHECK(strcmp((char *)(mem + c.r0), "hello_world") == 0, "std::string append='%s'", (char *)(mem + c.r0));

    uint32_t oss_va = guest_malloc(mem, 256u);
    reset_cpu(&c); c.r0 = oss_va; c.r1 = 0x10u;
    call_import(&c, mem, find_stub("__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode"));
    reset_cpu(&c); c.r0 = oss_va; c.r1 = guest_strdup(mem, "car_");
    call_import(&c, mem, find_stub("__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKc"));
    reset_cpu(&c); c.r0 = oss_va; c.r1 = 5u;
    call_import(&c, mem, find_stub("__ZNSolsEi"));
    reset_cpu(&c); c.r0 = str2_va; c.r1 = oss_va;
    call_import(&c, mem, find_stub("__ZNKSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE3strEv"));
    reset_cpu(&c); c.r0 = str2_va;
    call_import(&c, mem, find_stub("__ZNKSs5c_strEv"));
    CHECK(strcmp((char *)(mem + c.r0), "car_5") == 0, "ostringstream='%s'", (char *)(mem + c.r0));

    /* 6. Test CGAffineTransformMakeRotation & CGRectInset */
    uint32_t xf_va = guest_malloc(mem, 24u);
    reset_cpu(&c); c.r0 = xf_va; c.r1 = f32_to_u32(0.0f);
    call_import(&c, mem, find_stub("_CGAffineTransformMakeRotation"));
    CHECK(fabsf(u32_to_f32(ld4(mem, xf_va)) - 1.0f) < 1e-6f, "CGAffineTransformMakeRotation(0)");

    uint32_t rc_va = guest_malloc(mem, 16u);
    reset_cpu(&c);
    c.r0 = rc_va;
    c.r1 = f32_to_u32(10.0f); c.r2 = f32_to_u32(20.0f); c.r3 = f32_to_u32(100.0f);
    st4(mem, c.sp + 0u, f32_to_u32(80.0f));
    st4(mem, c.sp + 4u, f32_to_u32(5.0f));
    st4(mem, c.sp + 8u, f32_to_u32(10.0f));
    call_import(&c, mem, find_stub("_CGRectInset"));
    CHECK(fabsf(u32_to_f32(ld4(mem, rc_va + 0u)) - 15.0f) < 1e-5f, "CGRectInset.x");
    CHECK(fabsf(u32_to_f32(ld4(mem, rc_va + 8u)) - 90.0f) < 1e-5f, "CGRectInset.w");
    CHECK(fabsf(u32_to_f32(ld4(mem, rc_va + 12u)) - 60.0f) < 1e-5f, "CGRectInset.h");

    /* 7. Test VFS read of res/file000000.dat exact size & header magic */
    uint32_t fva = vfs_fopen(mem, "res/file000000.dat", "rb");
    CHECK(fva != 0u, "vfs_fopen res/file000000.dat");
    if (fva) {
        vfs_fseek(fva, 0, SEEK_END);
        int32_t flen = vfs_ftell(fva);
        vfs_fseek(fva, 0, SEEK_SET);
        uint32_t rbuf = guest_malloc(mem, 128u);
        uint32_t nr = vfs_fread(mem, rbuf, 1u, 16u, fva);
        CHECK(flen == 26465 && nr == 16u && mem[rbuf] == 0xb5 && mem[rbuf + 1] == 0xda,
              "read file000000.dat (len=%d nr=%u b0=0x%02x b1=0x%02x)", flen, nr, mem[rbuf], mem[rbuf+1]);
        vfs_fclose(fva);
    }

    printf("DIFF_TEST pass=%d fail=%d\n", g_pass, g_fail);
    VirtualFree(mem, 0, MEM_RELEASE);
    return g_fail ? 1 : 0;
}
