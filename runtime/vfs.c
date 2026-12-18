#define _CRT_SECURE_NO_WARNINGS
#include "runtime/vfs.h"
#include "runtime/mem.h"
#include <windows.h>
#include <ctype.h>
#include <errno.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define GUEST_FILE_BASE 0x1F000000u
#define GUEST_FILE_STRIDE 64u
#define MAX_GUEST_FILES 1024

#define GUEST_DIR_BASE 0x1F100000u
#define GUEST_DIR_STRIDE 512u
#define MAX_GUEST_DIRS 32

typedef struct {
    FILE *fp;
    int fd;
    int in_use;
    int is_std;
} GuestFileSlot;

typedef struct {
    WIN32_FIND_DATAA ffd;
    HANDLE hFind;
    int first_pending;
    int in_use;
    uint32_t va;
} GuestDirSlot;

static char g_root_dir[MAX_PATH];
static char g_app_dir[MAX_PATH];
static char g_userdata_dir[MAX_PATH];
static GuestFileSlot g_files[MAX_GUEST_FILES];
static GuestDirSlot g_dirs[MAX_GUEST_DIRS];
static CRITICAL_SECTION g_vfs_cs;
static int g_vfs_inited = 0;

static void ensure_dir_tree(const char *path) {
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 3; *p; p++) {
        if (*p == '\\' || *p == '/') {
            char old = *p;
            *p = '\0';
            CreateDirectoryA(tmp, NULL);
            *p = old;
        }
    }
    CreateDirectoryA(tmp, NULL);
}

static void ensure_parent_dirs(const char *file_path) {
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s", file_path);
    char *last = strrchr(tmp, '\\');
    if (!last) last = strrchr(tmp, '/');
    if (last && last > tmp + 2) {
        *last = '\0';
        ensure_dir_tree(tmp);
    }
}

static int vfs_dir_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void vfs_copy_trimmed_path(char *dst, size_t dst_cap, const char *src) {
    if (!dst || dst_cap == 0) return;
    snprintf(dst, dst_cap, "%s", src ? src : "");
    size_t n = strlen(dst);
    while (n > 1 && (dst[n - 1] == '\\' || dst[n - 1] == '/')) {
        if (n == 3 && dst[1] == ':') break;
        dst[--n] = '\0';
    }
}

static void vfs_assign_path(char *dst, size_t dst_cap, const char *src) {
    size_t len = strlen(src);
    if (len >= dst_cap) len = dst_cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void vfs_init(const char *root_dir, uint8_t *mem, uint32_t stderr_ptr_va) {
    if (g_vfs_inited) return;
    _setmaxstdio(2048);
    InitializeCriticalSection(&g_vfs_cs);
    vfs_copy_trimmed_path(g_root_dir, sizeof(g_root_dir), root_dir);

    char cand[MAX_PATH * 2];
    const char *app_rel[] = {
        "analysis\\ipa_extract\\Payload\\Asphalt6.app",
        "Payload\\Asphalt6.app",
        "Asphalt6.app",
    };
    int found_app = 0;
    for (int i = 0; i < 3; i++) {
        snprintf(cand, sizeof(cand), "%s\\%s", g_root_dir, app_rel[i]);
        if (vfs_dir_exists(cand)) {
            vfs_assign_path(g_app_dir, sizeof(g_app_dir), cand);
            found_app = 1;
            break;
        }
    }
    if (!found_app) {
        snprintf(cand, sizeof(cand), "%s\\%s", g_root_dir, app_rel[0]);
        vfs_assign_path(g_app_dir, sizeof(g_app_dir), cand);
    }

    snprintf(cand, sizeof(cand), "%s\\build", g_root_dir);
    if (vfs_dir_exists(cand)) {
        snprintf(cand, sizeof(cand), "%s\\build\\userdata", g_root_dir);
    } else {
        snprintf(cand, sizeof(cand), "%s\\userdata", g_root_dir);
    }
    vfs_assign_path(g_userdata_dir, sizeof(g_userdata_dir), cand);
    ensure_dir_tree(g_userdata_dir);

    char sub[MAX_PATH + 32];
    snprintf(sub, sizeof(sub), "%s\\Documents", g_userdata_dir);
    ensure_dir_tree(sub);
    snprintf(sub, sizeof(sub), "%s\\Library\\Preferences", g_userdata_dir);
    ensure_dir_tree(sub);
    snprintf(sub, sizeof(sub), "%s\\Library\\Caches", g_userdata_dir);
    ensure_dir_tree(sub);
    snprintf(sub, sizeof(sub), "%s\\tmp", g_userdata_dir);
    ensure_dir_tree(sub);

    memset(g_files, 0, sizeof(g_files));
    memset(g_dirs, 0, sizeof(g_dirs));

    /* Slot 0=stdin, 1=stdout, 2=stderr (bound to ___stderrp) */
    g_files[0].fp = stdin;  g_files[0].fd = 0; g_files[0].in_use = 1; g_files[0].is_std = 1;
    g_files[1].fp = stdout; g_files[1].fd = 1; g_files[1].in_use = 1; g_files[1].is_std = 1;
    g_files[2].fp = stderr; g_files[2].fd = 2; g_files[2].in_use = 1; g_files[2].is_std = 1;
    if (mem && stderr_ptr_va) {
        uint32_t stderr_struct_va = ld4(mem, stderr_ptr_va);
        if (stderr_struct_va) {
            /* Keep ___stderrp mapped cleanly if guest inspects it */
        }
    }
    g_vfs_inited = 1;
}

const char *vfs_app_dir(void) { return g_app_dir; }
const char *vfs_userdata_dir(void) { return g_userdata_dir; }

static void sanitize_rel(const char *in, char *out, size_t cap) {
    size_t n = 0;
    while (*in == '/' || *in == '\\') in++;
    while (*in && n + 1 < cap) {
        char ch = *in++;
        if (ch == '/') ch = '\\';
        if (ch == '\\' && n > 0 && out[n - 1] == '\\') continue;
        out[n++] = ch;
    }
    out[n] = '\0';
}

static const char *ci_strstr(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return haystack;
    for (const char *p = haystack; *p; p++) {
        if (_strnicmp(p, needle, nlen) == 0) return p;
    }
    return NULL;
}

int vfs_resolve_path(const char *guest_path, char *out_host, size_t out_cap, int for_write) {
    if (!guest_path || !*guest_path) return -1;
    char norm[1024];
    size_t i = 0;
    for (; guest_path[i] && i + 1 < sizeof(norm); i++) {
        norm[i] = (guest_path[i] == '\\') ? '/' : guest_path[i];
    }
    norm[i] = '\0';

    /* Strip bundle path prefix (case-insensitive for Asphalt6.app vs Asphalt6.app) */
    const char *app_hit = ci_strstr(norm, "Asphalt6.app");
    if (app_hit) {
        const char *rel = app_hit + strlen("Asphalt6.app");
        while (*rel == '/') rel++;
        char srel[512];
        sanitize_rel(rel, srel, sizeof(srel));
        if (!for_write) {
            snprintf(out_host, out_cap, "%s\\%s", g_app_dir, srel);
            if (GetFileAttributesA(out_host) != INVALID_FILE_ATTRIBUTES) return 0;
            if (_strnicmp(srel, "data\\", 4) != 0) {
                char res_cand[1024];
                snprintf(res_cand, sizeof(res_cand), "%s\\data\\%s", g_app_dir, srel);
                if (GetFileAttributesA(res_cand) != INVALID_FILE_ATTRIBUTES) {
                    snprintf(out_host, out_cap, "%s", res_cand);
                    return 0;
                }
            }
            return 0;
        }
        snprintf(out_host, out_cap, "%s\\app_rw\\%s", g_userdata_dir, srel);
        return 0;
    }

    /* Writable Documents / Library / tmp sandbox containers */
    const char *rw_markers[] = { "/Documents/", "Documents/", "/Library/", "Library/", "/tmp/", "tmp/", "/var/mobile/" };
    for (size_t k = 0; k < sizeof(rw_markers) / sizeof(rw_markers[0]); k++) {
        const char *hit = strstr(norm, rw_markers[k]);
        if (hit) {
            const char *sub = hit;
            while (*sub == '/') sub++;
            if (strncmp(sub, "var/mobile/", 11) == 0) {
                const char *doc = strstr(sub, "Documents");
                const char *lib = strstr(sub, "Library");
                sub = doc ? doc : (lib ? lib : sub + 11);
            }
            char srel[512];
            sanitize_rel(sub, srel, sizeof(srel));
            snprintf(out_host, out_cap, "%s\\%s", g_userdata_dir, srel);
            return 0;
        }
    }

    /* Relative or other path: if read-only, try userdata first then app_dir */
    char srel[512];
    sanitize_rel(norm, srel, sizeof(srel));
    if (for_write) {
        snprintf(out_host, out_cap, "%s\\%s", g_userdata_dir, srel);
        return 0;
    }
    snprintf(out_host, out_cap, "%s\\%s", g_userdata_dir, srel);
    if (GetFileAttributesA(out_host) != INVALID_FILE_ATTRIBUTES) return 0;

    snprintf(out_host, out_cap, "%s\\%s", g_app_dir, srel);
    if (GetFileAttributesA(out_host) != INVALID_FILE_ATTRIBUTES) return 0;

    /* Fallback into res/ inside Asphalt6.app */
    snprintf(out_host, out_cap, "%s\\data\\%s", g_app_dir, srel);
    return 0;
}

static int is_write_mode(const char *mode) {
    if (!mode) return 0;
    return strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+');
}

uint32_t vfs_fopen(uint8_t *mem, const char *path, const char *mode) {
    char host_path[MAX_PATH];
    int for_write = is_write_mode(mode);
    if (vfs_resolve_path(path, host_path, sizeof(host_path), for_write) != 0) return 0;
    if (for_write) ensure_parent_dirs(host_path);

    /* Force binary mode on Windows so CRLF translation doesn't corrupt binary DATs/ZIPs */
    char bin_mode[16];
    snprintf(bin_mode, sizeof(bin_mode), "%s", mode ? mode : "rb");
    if (!strchr(bin_mode, 'b') && !strchr(bin_mode, 't')) {
        size_t len = strlen(bin_mode);
        if (len + 1 < sizeof(bin_mode)) {
            bin_mode[len] = 'b';
            bin_mode[len + 1] = '\0';
        }
    }

    FILE *fp = fopen(host_path, bin_mode);
    if (!fp) {
        static int vfs_log = -1;
        if (vfs_log < 0) vfs_log = getenv("FF_VFS_LOG") ? atoi(getenv("FF_VFS_LOG")) : 0;
        if (vfs_log) fprintf(stderr, "[VFS] fopen FAIL path='%s' host='%s' mode='%s'\n", path ? path : "", host_path, bin_mode);
        return 0;
    }

    EnterCriticalSection(&g_vfs_cs);
    int slot = -1;
    for (int i = 3; i < MAX_GUEST_FILES; i++) {
        if (!g_files[i].in_use) {
            slot = i;
            g_files[i].fp = fp;
            g_files[i].fd = _fileno(fp);
            g_files[i].in_use = 1;
            g_files[i].is_std = 0;
            break;
        }
    }
    LeaveCriticalSection(&g_vfs_cs);
    if (slot < 0) {
        fprintf(stderr, "WARN: vfs MAX_GUEST_FILES (%d) exhausted on '%s'\n", MAX_GUEST_FILES, path ? path : "");
        fclose(fp);
        return 0;
    }
    uint32_t va = GUEST_FILE_BASE + (uint32_t)slot * GUEST_FILE_STRIDE;
    memset(mem + va, 0, GUEST_FILE_STRIDE);
    st4(mem, va, (uint32_t)slot);
    return va;
}

static int file_va_to_slot(uint32_t file_va) {
    if (file_va >= GUEST_FILE_BASE && file_va < GUEST_FILE_BASE + MAX_GUEST_FILES * GUEST_FILE_STRIDE) {
        return (int)((file_va - GUEST_FILE_BASE) / GUEST_FILE_STRIDE);
    }
    /* Match ___stderrp synthetic struct (va in synthetic arena where word0 == 2) */
    return -1;
}

FILE *vfs_host_fp(uint32_t file_va) {
    int slot = file_va_to_slot(file_va);
    if (slot >= 0 && slot < MAX_GUEST_FILES && g_files[slot].in_use) {
        return g_files[slot].fp;
    }
    /* Check if stderr synthetic struct */
    if (file_va >= 0x00750000u && file_va < 0x00800000u) return stderr;
    return NULL;
}

FILE *vfs_host_fp_by_fd(int fd) {
    for (int i = 0; i < MAX_GUEST_FILES; i++) {
        if (g_files[i].in_use && g_files[i].fd == fd) return g_files[i].fp;
    }
    return NULL;
}

int vfs_fclose(uint32_t file_va) {
    int slot = file_va_to_slot(file_va);
    if (slot < 3 || slot >= MAX_GUEST_FILES || !g_files[slot].in_use) return -1;
    EnterCriticalSection(&g_vfs_cs);
    FILE *fp = g_files[slot].fp;
    g_files[slot].in_use = 0;
    g_files[slot].fp = NULL;
    g_files[slot].fd = -1;
    LeaveCriticalSection(&g_vfs_cs);
    return fp ? fclose(fp) : 0;
}

uint32_t vfs_fread(uint8_t *mem, uint32_t dst_va, uint32_t size, uint32_t count, uint32_t file_va) {
    FILE *fp = vfs_host_fp(file_va);
    if (!fp || size == 0 || count == 0) return 0;
    return (uint32_t)fread(mem + dst_va, size, count, fp);
}

uint32_t vfs_fwrite(const uint8_t *mem, uint32_t src_va, uint32_t size, uint32_t count, uint32_t file_va) {
    FILE *fp = vfs_host_fp(file_va);
    if (!fp || size == 0 || count == 0) return 0;
    return (uint32_t)fwrite(mem + src_va, size, count, fp);
}

int vfs_fseek(uint32_t file_va, int32_t offset, int whence) {
    FILE *fp = vfs_host_fp(file_va);
    if (!fp) return -1;
    return fseek(fp, offset, whence);
}

int32_t vfs_ftell(uint32_t file_va) {
    FILE *fp = vfs_host_fp(file_va);
    if (!fp) return -1;
    return (int32_t)ftell(fp);
}

int vfs_fflush(uint32_t file_va) {
    FILE *fp = file_va ? vfs_host_fp(file_va) : NULL;
    return fflush(fp);
}

int vfs_fileno(uint32_t file_va) {
    int slot = file_va_to_slot(file_va);
    if (slot >= 0 && slot < MAX_GUEST_FILES && g_files[slot].in_use) return g_files[slot].fd;
    return -1;
}

uint32_t vfs_opendir(uint8_t *mem, const char *path) {
    char host_path[MAX_PATH], pat[MAX_PATH + 8];
    if (vfs_resolve_path(path, host_path, sizeof(host_path), 0) != 0) return 0;
    snprintf(pat, sizeof(pat), "%s\\*", host_path);
    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(pat, &ffd);
    if (h == INVALID_HANDLE_VALUE) return 0;

    EnterCriticalSection(&g_vfs_cs);
    int slot = -1;
    for (int i = 0; i < MAX_GUEST_DIRS; i++) {
        if (!g_dirs[i].in_use) {
            slot = i;
            g_dirs[i].in_use = 1;
            g_dirs[i].hFind = h;
            g_dirs[i].ffd = ffd;
            g_dirs[i].first_pending = 1;
            g_dirs[i].va = GUEST_DIR_BASE + (uint32_t)i * GUEST_DIR_STRIDE;
            break;
        }
    }
    LeaveCriticalSection(&g_vfs_cs);
    if (slot < 0) {
        FindClose(h);
        return 0;
    }
    memset(mem + g_dirs[slot].va, 0, GUEST_DIR_STRIDE);
    return g_dirs[slot].va;
}

uint32_t vfs_readdir(uint8_t *mem, uint32_t dir_va) {
    if (dir_va < GUEST_DIR_BASE || dir_va >= GUEST_DIR_BASE + MAX_GUEST_DIRS * GUEST_DIR_STRIDE) return 0;
    int slot = (int)((dir_va - GUEST_DIR_BASE) / GUEST_DIR_STRIDE);
    if (!g_dirs[slot].in_use) return 0;
    if (g_dirs[slot].first_pending) {
        g_dirs[slot].first_pending = 0;
    } else {
        if (!FindNextFileA(g_dirs[slot].hFind, &g_dirs[slot].ffd)) return 0;
    }
    /* Darwin 32-bit struct dirent: d_ino(4@0), d_reclen(2@4), d_type(1@6), d_namlen(1@7), d_name(256@8) */
    uint32_t de_va = dir_va + 64u;
    const char *nm = g_dirs[slot].ffd.cFileName;
    size_t nlen = strlen(nm);
    if (nlen > 250) nlen = 250;
    st4(mem, de_va + 0, 1u);
    st2(mem, de_va + 4, (uint16_t)(8u + nlen + 1u));
    st1(mem, de_va + 6, (g_dirs[slot].ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 4u : 8u);
    st1(mem, de_va + 7, (uint8_t)nlen);
    memcpy(mem + de_va + 8, nm, nlen);
    mem[de_va + 8 + nlen] = '\0';
    return de_va;
}

int vfs_closedir(uint32_t dir_va) {
    if (dir_va < GUEST_DIR_BASE || dir_va >= GUEST_DIR_BASE + MAX_GUEST_DIRS * GUEST_DIR_STRIDE) return -1;
    int slot = (int)((dir_va - GUEST_DIR_BASE) / GUEST_DIR_STRIDE);
    if (!g_dirs[slot].in_use) return -1;
    FindClose(g_dirs[slot].hFind);
    g_dirs[slot].in_use = 0;
    return 0;
}

int vfs_stat(const char *path, uint8_t *guest_stat_buf) {
    char host_path[MAX_PATH];
    if (vfs_resolve_path(path, host_path, sizeof(host_path), 0) != 0) return -1;
    struct _stat64 st;
    if (_stat64(host_path, &st) != 0) return -1;
    /* Darwin ARM 32-bit struct stat: 108 bytes (st_mode @ +8 (u16), st_size @ +60 (i64)).
       Never write more than 108 bytes: callers allocate exactly sizeof(struct stat). */
    uint8_t sbuf[108];
    memset(sbuf, 0, sizeof(sbuf));
    uint16_t mode = (st.st_mode & _S_IFDIR) ? 0040755u : 0100644u;
    memcpy(sbuf + 8, &mode, 2);
    int64_t sz = (int64_t)st.st_size;
    if (guest_stat_buf) memcpy(guest_stat_buf, sbuf, sizeof(sbuf));
    return 0;
}
