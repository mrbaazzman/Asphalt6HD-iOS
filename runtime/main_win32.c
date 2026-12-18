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
#include "runtime/resolution.h"
#include "runtime/video.h"
#include "runtime/controls.h"
#include "runtime/overrides.h"
#include "build/gen/guest_imports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dispatch_init(void);
void dispatch_dump_trace(void);
static uint8_t *g_guest_mem_base = NULL;
static int g_has_console = 0;
static int g_headless_mode = 0;

static int std_handle_valid(DWORD std_id) {
    HANDLE h = GetStdHandle(std_id);
    if (!h || h == INVALID_HANDLE_VALUE) return 0;
    return GetFileType(h) != FILE_TYPE_UNKNOWN;
}

static void init_console_if_needed(void) {
    int out_ok = std_handle_valid(STD_OUTPUT_HANDLE);
    int err_ok = std_handle_valid(STD_ERROR_HANDLE);
    if (out_ok || err_ok) {
        g_has_console = 1;
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_has_console = 1;
        if (!out_ok) freopen("CONOUT$", "w", stdout);
        if (!err_ok) freopen("CONOUT$", "w", stderr);
    }
}

static void report_fatal(const char *msg) {
    fprintf(stderr, "FATAL: %s\n", msg);
    fflush(stderr);
    if (!g_headless_mode && !g_has_console) {
        MessageBoxA(NULL, msg, "Asphalt 6 HD", MB_OK | MB_ICONERROR);
    }
}

static LONG WINAPI seh_crash_handler(EXCEPTION_POINTERS *ep) {
    DWORD code = ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    PVOID addr = ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : NULL;
    if (code == 0x406D1388u || code == 0x40010006u) return EXCEPTION_CONTINUE_SEARCH;
    ULONG_PTR fault_va = (ep->ExceptionRecord && ep->ExceptionRecord->NumberParameters >= 2)
        ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    int64_t guest_off = g_guest_mem_base ? ((int64_t)fault_va - (int64_t)(uintptr_t)g_guest_mem_base) : -1;
    char msg[512];
    uintptr_t host_rva = (uintptr_t)addr - (uintptr_t)GetModuleHandleA(NULL);
    snprintf(msg, sizeof(msg),
             "FATAL HOST EXCEPTION 0x%08lx at host %p (rva=0x%llx, access=0x%llx, guest_off=0x%llx)",
             (unsigned long)code, addr, (unsigned long long)host_rva, (unsigned long long)fault_va, (unsigned long long)guest_off);
    fprintf(stderr, "\n%s\n", msg);
    if (g_guest_mem_base) {
        fprintf(stderr, "DBG globals: 0x3903b0=%08x 0x7477d0={%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x}\n",
            *(uint32_t *)(g_guest_mem_base + 0x3903b0),
            *(uint32_t *)(g_guest_mem_base + 0x7477d0), *(uint32_t *)(g_guest_mem_base + 0x7477d4),
            *(uint32_t *)(g_guest_mem_base + 0x7477d8), *(uint32_t *)(g_guest_mem_base + 0x7477dc),
            *(uint32_t *)(g_guest_mem_base + 0x7477e0), *(uint32_t *)(g_guest_mem_base + 0x7477e4),
            *(uint32_t *)(g_guest_mem_base + 0x7477e8), *(uint32_t *)(g_guest_mem_base + 0x7477ec),
            *(uint32_t *)(g_guest_mem_base + 0x7477f0));
    }
    dispatch_dump_trace();
    fflush(stderr);
    if (!g_headless_mode && !g_has_console && !IsDebuggerPresent()) {
        MessageBoxA(NULL, msg, "Asphalt 6 HD - Crash", MB_OK | MB_ICONERROR);
    }
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER;
}

static int file_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void strip_trailing_sep(char *path) {
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '\\' || path[n - 1] == '/')) {
        if (n == 3 && path[1] == ':') break;
        path[--n] = '\0';
    }
}

static void canonicalize_dir(const char *in_path, char *out, size_t cap) {
    DWORD n = GetFullPathNameA(in_path, (DWORD)cap, out, NULL);
    if (n == 0 || n >= cap) {
        snprintf(out, cap, "%s", in_path ? in_path : ".");
    }
    strip_trailing_sep(out);
}

static int has_app_bundle(const char *root) {
    char cand[1280];
    const char *rels[] = {
        "analysis\\ipa_extract\\Payload\\Asphalt6.app",
        "Payload\\Asphalt6.app",
        "Asphalt6.app",
    };
    for (int i = 0; i < 3; i++) {
        snprintf(cand, sizeof(cand), "%s\\%s", root, rels[i]);
        if (dir_exists(cand)) return 1;
    }
    return 0;
}

static int find_default_root(const char *exe_dir, char *out_root, size_t cap) {
    char exe_parent[1040];
    char exe_grand[1040];
    snprintf(exe_parent, sizeof(exe_parent), "%s\\..", exe_dir);
    snprintf(exe_grand, sizeof(exe_grand), "%s\\..\\..", exe_dir);
    const char *cands[] = { ".", "..", exe_dir, exe_parent, exe_grand };
    for (int i = 0; i < 5; i++) {
        char abs_cand[1024];
        canonicalize_dir(cands[i], abs_cand, sizeof(abs_cand));
        if (has_app_bundle(abs_cand)) {
            snprintf(out_root, cap, "%s", abs_cand);
            return 1;
        }
    }
    canonicalize_dir(".", out_root, cap);
    return 0;
}

static void dir_of_exe(char *out, size_t cap) {
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) {
        snprintf(out, cap, ".");
        return;
    }
    char *sep = strrchr(out, '\\');
    char *sep2 = strrchr(out, '/');
    if (sep2 && (!sep || sep2 > sep)) sep = sep2;
    if (sep) *sep = '\0';
    else snprintf(out, cap, ".");
    strip_trailing_sep(out);
}

static int load_guest_bin(const char *path, uint8_t *mem, size_t mem_cap) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || (size_t)sz > mem_cap) {
        fclose(fp);
        return -1;
    }
    size_t got = fread(mem, 1, (size_t)sz, fp);
    fclose(fp);
    return (got == (size_t)sz) ? 0 : -1;
}

static DWORD WINAPI watchdog_thread(LPVOID param) {
    DWORD ms = (DWORD)(uintptr_t)param;
    Sleep(ms);
    fprintf(stderr, "\n[WATCHDOG] timeout after %lu ms\n", (unsigned long)ms);
    dispatch_dump_trace();
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 124);
    return 0;
}

int main(int argc, char **argv) {
    gl_win32_enable_dpi_awareness();
    init_console_if_needed();
    AddVectoredExceptionHandler(1, seh_crash_handler);
    SetUnhandledExceptionFilter(seh_crash_handler);

    int test_ctors = 0;
    int headless = 0;
    int max_frames = 0;
    int cli_w = 0, cli_h = 0;
    int cli_fullscreen = -1;
    int root_explicit = 0;
    const char *root_dir = ".";
    const char *guest_path = NULL;
    const char *angle_dir = NULL;
    const char *capture_dir = NULL;
    const char *capture_audio = NULL;
    const char *script_spec = getenv("FF_SCRIPT_INPUT");
    int capture_step = 30;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test-ctors") == 0) {
            test_ctors = 1;
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            cli_fullscreen = 1;
        } else if (strcmp(argv[i], "--windowed") == 0) {
            cli_fullscreen = 0;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            cli_w = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            cli_h = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            root_dir = argv[++i];
            root_explicit = 1;
        } else if (strcmp(argv[i], "--guest") == 0 && i + 1 < argc) {
            guest_path = argv[++i];
        } else if (strcmp(argv[i], "--angle-dir") == 0 && i + 1 < argc) {
            angle_dir = argv[++i];
        } else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            capture_dir = argv[++i];
        } else if (strcmp(argv[i], "--capture-audio") == 0 && i + 1 < argc) {
            capture_audio = argv[++i];
        } else if (strcmp(argv[i], "--capture-step") == 0 && i + 1 < argc) {
            capture_step = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script_spec = argv[++i];
        }
    }
    g_headless_mode = headless;

    char exe_dir[1024];
    dir_of_exe(exe_dir, sizeof(exe_dir));

    char resolved_root[1024];
    int root_has_assets = 0;
    if (root_explicit) {
        canonicalize_dir(root_dir, resolved_root, sizeof(resolved_root));
        root_dir = resolved_root;
        root_has_assets = has_app_bundle(root_dir);
    } else {
        root_has_assets = find_default_root(exe_dir, resolved_root, sizeof(resolved_root));
        root_dir = resolved_root;
    }

    if (!test_ctors && !root_has_assets) {
        char err[1400];
        snprintf(err, sizeof(err),
                 "Could not locate game assets (Asphalt6.app).\n\n"
                 "Searched near CWD and executable folder:\n  %s\n\n"
                 "Expected analysis\\ipa_extract\\Payload\\Asphalt6.app, Payload\\Asphalt6.app, or Asphalt6.app.",
                 exe_dir);
        report_fatal(err);
        return 1;
    }

    video_set_root(root_dir);
    video_init();
    controls_set_root(root_dir);
    controls_init();
    int width = ASPHALT6_DEFAULT_W, height = ASPHALT6_DEFAULT_H;
    video_get_startup_size(&width, &height, 0);
    res_init_default(&width, &height); /* applies ASPHALT6_W / ASPHALT6_H env vars if set */
    int has_explicit_wh = ((cli_w >= 320 && cli_h >= 240) ||
                           (getenv("ASPHALT6_W") && getenv("ASPHALT6_H")) ||
                           (getenv("ASPHALT6_WIDTH") && getenv("ASPHALT6_HEIGHT")));
    if (cli_w >= 320) width = cli_w;
    if (cli_h >= 240) height = cli_h;
    int start_fs = headless ? 0 : video_wants_fullscreen(cli_fullscreen);
    if (start_fs && !has_explicit_wh) {
        gl_win32_query_monitor_size(&width, &height);
    }

    char default_guest[1200];
    if (!guest_path) {
        snprintf(default_guest, sizeof(default_guest), "%s\\guest.bin", exe_dir);
        if (!file_exists(default_guest)) {
            snprintf(default_guest, sizeof(default_guest), "%s\\build\\guest.bin", root_dir);
        }
        if (!file_exists(default_guest)) {
            snprintf(default_guest, sizeof(default_guest), "%s\\guest.bin", root_dir);
        }
        if (!file_exists(default_guest)) {
            snprintf(default_guest, sizeof(default_guest), "%s\\guest.bin", exe_dir);
        }
        guest_path = default_guest;
    }

    char default_angle[1200];
    if (!angle_dir) {
        snprintf(default_angle, sizeof(default_angle), "%s\\libEGL.dll", exe_dir);
        if (file_exists(default_angle)) {
            angle_dir = exe_dir;
        } else {
            snprintf(default_angle, sizeof(default_angle), "%s\\build", root_dir);
            char probe_egl[1280];
            snprintf(probe_egl, sizeof(probe_egl), "%s\\libEGL.dll", default_angle);
            angle_dir = file_exists(probe_egl) ? default_angle : exe_dir;
        }
    }

    uint8_t *mem = (uint8_t *)VirtualAlloc(NULL, GUEST_MEM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!mem) {
        char err[256];
        snprintf(err, sizeof(err), "VirtualAlloc(%u MiB) failed (%lu)",
                 (unsigned)(GUEST_MEM_SIZE / (1024u * 1024u)), (unsigned long)GetLastError());
        report_fatal(err);
        return 1;
    }
    g_guest_mem_base = mem;

    if (load_guest_bin(guest_path, mem, GUEST_MEM_SIZE) != 0) {
        char err[1400];
        snprintf(err, sizeof(err),
                 "Failed to load guest image:\n  %s\n\nEnsure guest.bin is next to asphalt6.exe or inside build\\.",
                 guest_path);
        report_fatal(err);
        VirtualFree(mem, 0, MEM_RELEASE);
        return 1;
    }

    dispatch_init();
    overrides_init(mem);
    guest_alloc_init(mem);
    vfs_init(root_dir, mem, GUEST_STDERR_PTR_VA);
    objc_rt_init(mem);

    /* Run all 417 __mod_init_func C++ / ObjC static initializers */
    Cpu c;
    memset(&c, 0, sizeof(c));
    c.sp = 0x1FFF0000u;

    uint32_t argv0 = guest_strdup(mem, "/var/mobile/Applications/Asphalt6HD/Asphalt6.app/Asphalt6");
    uint32_t argv_arr = 0x1FFF1000u;
    uint32_t envp_arr = 0x1FFF1020u;
    uint32_t apple_arr = 0x1FFF1040u;
    st4(mem, argv_arr + 0u, argv0);
    st4(mem, argv_arr + 4u, 0u);
    st4(mem, envp_arr + 0u, 0u);
    st4(mem, apple_arr + 0u, argv0);
    st4(mem, apple_arr + 4u, 0u);

    for (uint32_t i = 0; i < GUEST_MOD_INIT_COUNT; i++) {
        c.sp = 0x1FFF0000u;
        c.r0 = 1u;
        c.r1 = argv_arr;
        c.r2 = envp_arr;
        c.r3 = apple_arr;
        c.lr = 0u;
        call_target(&c, mem, g_mod_init_addrs[i]);
    }
    fprintf(stderr, "CTORS_OK count=%u\n", (unsigned)GUEST_MOD_INIT_COUNT);
    fflush(stderr);

    if (test_ctors) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return 0;
    }

    if (script_spec) objc_rt_set_script(script_spec);
    if (capture_audio) audio_win32_set_capture(capture_audio);
    gl_win32_set_capture_step(capture_step);
    gl_win32_set_fullscreen(start_fs);
    gl_win32_set_config(width, height, headless, max_frames, capture_dir);
    if (gl_win32_init(angle_dir, "Asphalt 6: Adrenaline (Static Recomp)") != 0) {
        char err[1400];
        snprintf(err, sizeof(err),
                 "Failed to initialize ANGLE / OpenGL ES graphics from:\n  %s\n\nEnsure libEGL.dll, libGLESv2.dll, and d3dcompiler_47.dll are present.",
                 angle_dir);
        report_fatal(err);
        VirtualFree(mem, 0, MEM_RELEASE);
        return 1;
    }
    fprintf(stderr, "GL_INIT_OK; entering _start 0x000cd214\n");
    fflush(stderr);
    const char *wd_env = getenv("FF_WATCHDOG");
    if (wd_env && atoi(wd_env) > 0) {
        CreateThread(NULL, 0, watchdog_thread, (LPVOID)(uintptr_t)(atoi(wd_env) * 1000), 0, NULL);
    }

    /* Darwin LC_UNIXTHREAD entry stack for crt1.o _start (0x000cd214):
     * [sp+0]=argc, [sp+4]=argv[0], [sp+8]=NULL, [sp+12]=envp NULL, [sp+16]=apple[0], [sp+20]=NULL */
    memset(&c, 0, sizeof(c));
    c.sp = 0x1FFE0000u;
    st4(mem, c.sp + 0u, 1u);
    st4(mem, c.sp + 4u, argv0);
    st4(mem, c.sp + 8u, 0u);
    st4(mem, c.sp + 12u, 0u);
    st4(mem, c.sp + 16u, argv0);
    st4(mem, c.sp + 20u, 0u);
    c.lr = 0u;

    call_target(&c, mem, 0x000cd214u);
    int rc = (int)c.r0;
    fprintf(stderr, "_start returned rc=%d\n", rc);
    fflush(stderr);

    audio_win32_shutdown();
    gl_win32_shutdown();
    VirtualFree(mem, 0, MEM_RELEASE);
    return rc;
}
