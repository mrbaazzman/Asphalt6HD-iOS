#define _CRT_SECURE_NO_WARNINGS
#include "runtime/objc_runtime.h"
#include "runtime/alloc.h"
#include "runtime/audio_win32.h"
#include "runtime/gl_win32.h"
#include "runtime/mem.h"
#include "runtime/pc_ui.h"
#include "runtime/resolution.h"
#include "runtime/controls.h"
#include "runtime/overrides.h"
#include "runtime/vfs.h"
#include "build/gen/guest_imports.h"
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Mach-O ObjC2 Guest Metadata Addresses ---- */
#define OBJC_CLASSLIST_VA 0x006CAD48u
#define OBJC_CLASSLIST_N  39u

typedef struct {
    char name[96];
    uint32_t cls_va;      /* Guest class_t VA (internal __objc_data or external synthetic) */
    uint32_t meta_va;
    uint32_t super_va;
    uint32_t inst_size;
    int is_internal;
} ObjcClassRec;

typedef enum {
    HOST_OBJ_GENERIC = 1,
    HOST_OBJ_STRING,
    HOST_OBJ_ARRAY,
    HOST_OBJ_DICTIONARY,
    HOST_OBJ_DATA,
    HOST_OBJ_NUMBER,
    HOST_OBJ_BUNDLE,
    HOST_OBJ_DEFAULTS,
    HOST_OBJ_WINDOW,
    HOST_OBJ_VIEW,
    HOST_OBJ_SCREEN,
    HOST_OBJ_DEVICE,
    HOST_OBJ_EAGL_CTX,
    HOST_OBJ_EAGL_LAYER,
    HOST_OBJ_COLOR,
    HOST_OBJ_FONT,
    HOST_OBJ_IMAGE,
    HOST_OBJ_TOUCH,
    HOST_OBJ_ACCEL,
    HOST_OBJ_ACCEL_EVENT,
    HOST_OBJ_TIMER,
    HOST_OBJ_URL,
    HOST_OBJ_DATE,
    HOST_OBJ_LOCALE,
    HOST_OBJ_LOCK,
    HOST_OBJ_CODER,
    HOST_OBJ_MOVIE,
    HOST_OBJ_NOTIF,
    HOST_OBJ_POOL,
} HostObjKind;

typedef struct HostObj {
    uint32_t guest_va;     /* Guest memory base of object: +0 isa, +4 host_magic */
    uint32_t cls_va;
    uint32_t slot_idx;
    HostObjKind kind;
    int retain_count;
    int in_free;
    char cls_name[64];

    /* Payload fields (used depending on kind) */
    char *str;
    uint32_t len;

    uint32_t *arr;
    uint32_t arr_count;
    uint32_t arr_cap;

    uint32_t *keys;
    uint32_t *vals;
    uint32_t dict_count;
    uint32_t dict_cap;

    uint8_t *blob;
    uint32_t blob_len;
    uint32_t blob_cap;
    uint32_t guest_blob_va;

    double num_val;
    int is_bool;

    float x, y, w, h;
    float px, py;
    float r, g, b, a;
    int tag;
    uint32_t target_va;
    uint32_t sel_va;
    double interval;
    int repeats;
    uint64_t next_fire_ms;

    uint32_t subviews_va;
    uint32_t layer_va;
    uint32_t window_va;
} HostObj;

#define MAX_CLASSES 256
#define INIT_HOST_OBJS 8192
#define MAX_HOST_OBJS_CAP (1u << 20)
#define HOST_OBJ_MAGIC 0x484F424Au /* 'HOBJ' */

static ObjcClassRec g_classes[MAX_CLASSES];
static uint32_t g_num_classes = 0;

static HostObj **g_host_objs = NULL;
static uint32_t g_cap_host_objs = 0;
static uint32_t g_num_host_objs = 0;
static uint32_t *g_free_slots = NULL;
static uint32_t g_num_free_slots = 0;
static uint32_t g_cap_free_slots = 0;
static CRITICAL_SECTION g_host_obj_cs;
static int g_host_obj_cs_init = 0;
static uint8_t *g_mem = NULL;

#define MAX_POOL_STACK 128
static uint32_t g_pool_stack[MAX_POOL_STACK];
static int g_pool_top = 0;

/* Singletons */
static uint32_t g_shared_app_va = 0;
static uint32_t g_main_bundle_va = 0;
static uint32_t g_std_defaults_va = 0;
static uint32_t g_main_screen_va = 0;
static uint32_t g_cur_device_va = 0;
static uint32_t g_file_mgr_va = 0;
static uint32_t g_notif_center_va = 0;
static uint32_t g_cur_locale_va = 0;
static uint32_t g_shared_accel_va = 0;
static uint32_t g_accel_delegate_va = 0;
static uint32_t g_accel_event_va = 0;
static uint32_t g_eagl_ctx_va = 0;
static uint32_t g_app_delegate_va = 0;
static uint32_t g_main_window_va = 0;
static uint32_t g_glview_va = 0;

/* Notification center observers */
typedef struct {
    int in_use;
    uint32_t observer_va;
    uint32_t sel_va;
    char name[128];
    uint32_t filter_obj_va;
} ObjcObserver;

#define MAX_OBSERVERS 64
static ObjcObserver g_observers[MAX_OBSERVERS];
static uint32_t g_pending_finish_movie_va = 0;
static uint32_t g_pending_preload_movie_va = 0;

static void post_notification(Cpu *c, uint8_t *mem, const char *name, uint32_t sender_va);
/* Active timer(s) */
static uint32_t g_timers[32];
static uint32_t g_num_timers = 0;

/* Virtual input / accel state */
static float g_tilt_x = 0.0f, g_tilt_y = 0.0f, g_tilt_z = -1.0f;
static int g_key_left = 0, g_key_right = 0, g_key_up = 0, g_key_down = 0, g_key_nitro = 0, g_key_brake = 0;

/* Helpers */
static inline const char *guest_cstr(uint32_t va) {
    return va ? (const char *)(g_mem + va) : "";
}

static uint32_t reg_class(const char *name, uint32_t cls_va, uint32_t meta_va, uint32_t super_va, uint32_t inst_size, int is_internal) {
    for (uint32_t i = 0; i < g_num_classes; i++) {
        if (strcmp(g_classes[i].name, name) == 0) {
            if (cls_va) g_classes[i].cls_va = cls_va;
            if (meta_va) g_classes[i].meta_va = meta_va;
            if (super_va) g_classes[i].super_va = super_va;
            if (inst_size) g_classes[i].inst_size = inst_size;
            return g_classes[i].cls_va;
        }
    }
    if (g_num_classes >= MAX_CLASSES) return 0;
    ObjcClassRec *r = &g_classes[g_num_classes++];
    snprintf(r->name, sizeof(r->name), "%s", name);
    r->cls_va = cls_va;
    r->meta_va = meta_va;
    r->super_va = super_va;
    r->inst_size = inst_size ? inst_size : 16u;
    r->is_internal = is_internal;
    return r->cls_va;
}

uint32_t objc_rt_find_class(const char *name) {
    if (!name) return 0;
    for (uint32_t i = 0; i < g_num_classes; i++) {
        if (strcmp(g_classes[i].name, name) == 0) return g_classes[i].cls_va;
    }
    return 0;
}

static ObjcClassRec *find_class_by_va(uint32_t va) {
    for (uint32_t i = 0; i < g_num_classes; i++) {
        if (g_classes[i].cls_va == va || g_classes[i].meta_va == va) return &g_classes[i];
    }
    return NULL;
}

static struct { uint32_t va; HostObj *obj; } g_side_objs[256];
static uint32_t g_num_side_objs = 0;

static void ensure_host_obj_table(void) {
    if (!g_host_obj_cs_init) {
        InitializeCriticalSection(&g_host_obj_cs);
        g_host_obj_cs_init = 1;
    }
    if (!g_host_objs) {
        g_cap_host_objs = INIT_HOST_OBJS;
        g_host_objs = (HostObj **)calloc(g_cap_host_objs, sizeof(HostObj *));
    }
}

static HostObj *host_obj_from_va(uint32_t va) {
    if (!va || !g_mem || va >= GUEST_MEM_SIZE - 16u || !g_host_objs) return NULL;
    if (ld4(g_mem, va + 4) == HOST_OBJ_MAGIC) {
        uint32_t idx = ld4(g_mem, va + 8);
        if (idx < g_num_host_objs) {
            HostObj *o = g_host_objs[idx];
            if (o && !o->in_free && o->guest_va == va) return o;
        }
    }
    for (uint32_t i = 0; i < g_num_side_objs; i++) {
        if (g_side_objs[i].va == va && g_side_objs[i].obj && !g_side_objs[i].obj->in_free) {
            return g_side_objs[i].obj;
        }
    }
    return NULL;
}

static uint32_t alloc_host_slot(HostObj *o) {
    ensure_host_obj_table();
    EnterCriticalSection(&g_host_obj_cs);
    uint32_t idx = UINT32_MAX;
    if (g_num_free_slots > 0) {
        idx = g_free_slots[--g_num_free_slots];
    } else {
        if (g_num_host_objs >= g_cap_host_objs) {
            if (g_cap_host_objs >= MAX_HOST_OBJS_CAP) {
                LeaveCriticalSection(&g_host_obj_cs);
                return UINT32_MAX;
            }
            uint32_t ncap = g_cap_host_objs * 2u;
            HostObj **nb = (HostObj **)realloc(g_host_objs, ncap * sizeof(HostObj *));
            if (!nb) {
                LeaveCriticalSection(&g_host_obj_cs);
                return UINT32_MAX;
            }
            memset(nb + g_cap_host_objs, 0, (ncap - g_cap_host_objs) * sizeof(HostObj *));
            g_host_objs = nb;
            g_cap_host_objs = ncap;
        }
        idx = g_num_host_objs++;
    }
    g_host_objs[idx] = o;
    o->slot_idx = idx;
    LeaveCriticalSection(&g_host_obj_cs);
    return idx;
}

static void free_host_slot(uint32_t idx) {
    if (!g_host_objs || idx >= g_num_host_objs) return;
    EnterCriticalSection(&g_host_obj_cs);
    g_host_objs[idx] = NULL;
    if (g_num_free_slots >= g_cap_free_slots) {
        uint32_t ncap = g_cap_free_slots ? g_cap_free_slots * 2u : 1024u;
        uint32_t *nf = (uint32_t *)realloc(g_free_slots, ncap * sizeof(uint32_t));
        if (nf) {
            g_free_slots = nf;
            g_cap_free_slots = ncap;
        }
    }
    if (g_num_free_slots < g_cap_free_slots) {
        g_free_slots[g_num_free_slots++] = idx;
    }
    LeaveCriticalSection(&g_host_obj_cs);
}

static void host_retain_va(uint32_t va) {
    HostObj *o = host_obj_from_va(va);
    if (o) o->retain_count++;
}

static void host_release_va(uint8_t *mem, uint32_t va);

static void pool_drain_contents(uint8_t *mem, HostObj *pool) {
    if (!pool || pool->kind != HOST_OBJ_POOL) return;
    while (pool->arr_count > 0) {
        uint32_t n = pool->arr_count;
        uint32_t *items = pool->arr;
        pool->arr = NULL;
        pool->arr_count = 0;
        pool->arr_cap = 0;
        for (uint32_t i = 0; i < n; i++) {
            host_release_va(mem, items[i]);
        }
        free(items);
    }
}

static void host_obj_free(uint8_t *mem, HostObj *o) {
    if (!o || o->in_free) return;
    o->in_free = 1;

    if (o->kind == HOST_OBJ_POOL) {
        for (int i = g_pool_top - 1; i >= 0; i--) {
            if (g_pool_stack[i] == o->guest_va) {
                for (int j = i; j + 1 < g_pool_top; j++) g_pool_stack[j] = g_pool_stack[j + 1];
                g_pool_top--;
                break;
            }
        }
        pool_drain_contents(mem, o);
    } else if (o->kind == HOST_OBJ_ARRAY) {
        for (uint32_t i = 0; i < o->arr_count; i++) {
            host_release_va(mem, o->arr[i]);
        }
    } else if (o->kind == HOST_OBJ_DICTIONARY || o->kind == HOST_OBJ_DEFAULTS) {
        for (uint32_t i = 0; i < o->dict_count; i++) {
            host_release_va(mem, o->keys[i]);
            host_release_va(mem, o->vals[i]);
        }
    }

    int is_side = 0;
    for (uint32_t i = 0; i < g_num_side_objs; i++) {
        if (g_side_objs[i].obj == o) {
            is_side = 1;
            g_side_objs[i] = g_side_objs[g_num_side_objs - 1];
            g_num_side_objs--;
            break;
        }
    }

    if (o->subviews_va) host_release_va(mem, o->subviews_va);
    if (o->layer_va) host_release_va(mem, o->layer_va);

    free(o->str);
    free(o->arr);
    free(o->keys);
    free(o->vals);
    free(o->blob);
    if (o->guest_blob_va && mem) {
        guest_free(mem, o->guest_blob_va);
    }
    if (!is_side && o->guest_va && mem) {
        st4(mem, o->guest_va + 4, 0u);
        st4(mem, o->guest_va + 8, 0u);
        guest_free(mem, o->guest_va);
    }
    free_host_slot(o->slot_idx);
    free(o);
}

static void host_release_va(uint8_t *mem, uint32_t va) {
    HostObj *o = host_obj_from_va(va);
    if (!o) return;
    if (--o->retain_count <= 0) {
        host_obj_free(mem, o);
    }
}

static uint32_t host_autorelease_va(uint8_t *mem, uint32_t va) {
    (void)mem;
    if (!va || g_pool_top <= 0) return va;
    HostObj *o = host_obj_from_va(va);
    if (!o || o->kind == HOST_OBJ_POOL) return va;
    HostObj *pool = host_obj_from_va(g_pool_stack[g_pool_top - 1]);
    if (pool && pool->kind == HOST_OBJ_POOL && !pool->in_free) {
        if (pool->arr_count >= pool->arr_cap) {
            uint32_t ncap = pool->arr_cap ? pool->arr_cap * 2u : 64u;
            uint32_t *na = (uint32_t *)realloc(pool->arr, ncap * sizeof(uint32_t));
            if (!na) return va;
            pool->arr = na;
            pool->arr_cap = ncap;
        }
        pool->arr[pool->arr_count++] = va;
    }
    return va;
}

static uint32_t intern_selector_va(uint8_t *mem, const char *sel) {
    if (!sel) sel = "";
    static struct { const char *key; uint32_t va; } g_sel_cache[256];
    static int g_sel_count = 0;
    for (int i = 0; i < g_sel_count; i++) {
        if (strcmp(g_sel_cache[i].key, sel) == 0) return g_sel_cache[i].va;
    }
    uint32_t va = guest_strdup(mem, sel);
    if (g_sel_count < 256) {
        g_sel_cache[g_sel_count].key = _strdup(sel);
        g_sel_cache[g_sel_count].va = va;
        g_sel_count++;
    }
    return va;
}

static HostObjKind kind_for_guest_class(uint8_t *mem, ObjcClassRec *cls_rec) {
    uint32_t cur = cls_rec ? cls_rec->cls_va : 0;
    for (int depth = 0; cur && depth < 16; depth++) {
        ObjcClassRec *r = find_class_by_va(cur);
        if (r) {
            if (strcmp(r->name, "UIWindow") == 0) return HOST_OBJ_WINDOW;
            if (strcmp(r->name, "UIView") == 0 || strcmp(r->name, "UIControl") == 0) return HOST_OBJ_VIEW;
            if (strcmp(r->name, "MPMoviePlayerController") == 0 || strcmp(r->name, "MPMoviePlayerViewController") == 0) return HOST_OBJ_MOVIE;
            cur = r->super_va;
        } else {
            cur = ld4(mem, cur + 4);
        }
    }
    return HOST_OBJ_GENERIC;
}

static void attach_side_host_obj(uint32_t va, uint32_t cls_va, const char *cls_name, HostObjKind kind) {
    if (g_num_side_objs >= 256) return;
    HostObj *o = (HostObj *)calloc(1, sizeof(HostObj));
    if (!o) return;
    uint32_t idx = alloc_host_slot(o);
    if (idx == UINT32_MAX) {
        free(o);
        return;
    }
    o->guest_va = va;
    o->cls_va = cls_va;
    o->kind = kind;
    o->retain_count = 1;
    snprintf(o->cls_name, sizeof(o->cls_name), "%s", cls_name ? cls_name : "NSObject");
    if (kind == HOST_OBJ_VIEW || kind == HOST_OBJ_WINDOW) {
        int w = 1024, h = 768;
        gl_win32_get_size(&w, &h);
        o->w = (float)w;
        o->h = (float)h;
    }
    g_side_objs[g_num_side_objs].va = va;
    g_side_objs[g_num_side_objs].obj = o;
    g_num_side_objs++;
}

static HostObj *create_host_obj(uint8_t *mem, uint32_t cls_va, const char *cls_name, HostObjKind kind, uint32_t extra_bytes) {
    ensure_host_obj_table();
    uint32_t alloc_sz = 16u + extra_bytes;
    if (alloc_sz < 64u) alloc_sz = 64u;
    uint32_t va = guest_calloc(mem, 1u, alloc_sz);
    if (!va) {
        fprintf(stderr, "FATAL: guest_calloc failed creating HostObj (%s)\n", cls_name ? cls_name : "?");
        return NULL;
    }
    HostObj *o = (HostObj *)calloc(1, sizeof(HostObj));
    if (!o) {
        guest_free(mem, va);
        return NULL;
    }
    uint32_t idx = alloc_host_slot(o);
    if (idx == UINT32_MAX) {
        guest_free(mem, va);
        free(o);
        fprintf(stderr, "FATAL: MAX_HOST_OBJS_CAP exceeded\n");
        return NULL;
    }
    o->guest_va = va;
    o->cls_va = cls_va;
    o->kind = kind;
    o->retain_count = 1;
    snprintf(o->cls_name, sizeof(o->cls_name), "%s", cls_name ? cls_name : "NSObject");
    st4(mem, va + 0, cls_va);
    st4(mem, va + 4, HOST_OBJ_MAGIC);
    st4(mem, va + 8, idx);
    if (kind == HOST_OBJ_POOL && g_pool_top < MAX_POOL_STACK) {
        g_pool_stack[g_pool_top++] = va;
    }
    return o;
}

static uint32_t ensure_ext_class(uint8_t *mem, const char *name) {
    uint32_t existing = objc_rt_find_class(name);
    if (existing) return existing;
    uint32_t c_va = guest_calloc(mem, 1, 32);
    uint32_t m_va = guest_calloc(mem, 1, 32);
    uint32_t ro_va = guest_calloc(mem, 1, 40);
    uint32_t nm_va = guest_strdup(mem, name);
    st4(mem, c_va + 0, m_va);
    st4(mem, c_va + 16, ro_va);
    st4(mem, ro_va + 16, nm_va);
    st4(mem, m_va + 16, ro_va);
    return reg_class(name, c_va, m_va, objc_rt_find_class("NSObject"), 32, 0);
}

uint32_t objc_rt_alloc_cfstr(uint8_t *mem, const char *utf8) {
    if (!utf8) utf8 = "";
    uint32_t ns_cls = objc_rt_find_class("NSString");
    if (!ns_cls) ns_cls = ensure_ext_class(mem, "NSString");
    HostObj *o = create_host_obj(mem, ns_cls, "NSString", HOST_OBJ_STRING, 16);
    if (!o) return 0;
    o->len = (uint32_t)strlen(utf8);
    o->str = _strdup(utf8);
    /* Populate guest CFString compatible fields (+0 isa, +8 cstr_va, +12 len) OR keep HOBJ at +4/+8?
       Keep HOBJ cleanly and store cstr in o->guest_blob_va */
    o->guest_blob_va = guest_strdup(mem, utf8);
    return host_autorelease_va(mem, o->guest_va);
}

const char *objc_rt_cstr(uint8_t *mem, uint32_t str_va) {
    if (!str_va) return NULL;
    uint32_t isa = ld4(mem, str_va + 0);
    if (isa == GUEST_CFSTR_ISA_VA) {
        uint32_t ptr = ld4(mem, str_va + 8);
        return ptr ? (const char *)(mem + ptr) : "";
    }
    HostObj *o = host_obj_from_va(str_va);
    if (o && o->kind == HOST_OBJ_STRING) {
        return o->str ? o->str : "";
    }
    return NULL;
}

static HostObjKind kind_for_class_name(const char *cname) {
    if (!cname) return HOST_OBJ_GENERIC;
    if (strcmp(cname, "NSAutoreleasePool") == 0) return HOST_OBJ_POOL;
    if (strstr(cname, "String") || strcmp(cname, "NSConstantString") == 0) return HOST_OBJ_STRING;
    if (strstr(cname, "Array") || strstr(cname, "Set")) return HOST_OBJ_ARRAY;
    if (strstr(cname, "Dictionary")) return HOST_OBJ_DICTIONARY;
    if (strstr(cname, "Data")) return HOST_OBJ_DATA;
    if (strcmp(cname, "NSNumber") == 0) return HOST_OBJ_NUMBER;
    if (strcmp(cname, "NSBundle") == 0) return HOST_OBJ_BUNDLE;
    if (strcmp(cname, "NSUserDefaults") == 0) return HOST_OBJ_DEFAULTS;
    if (strcmp(cname, "UIWindow") == 0) return HOST_OBJ_WINDOW;
    if (strcmp(cname, "UIView") == 0 || strstr(cname, "Control") || strstr(cname, "Button") || strstr(cname, "Label") || strstr(cname, "ScrollView") || strstr(cname, "Text")) return HOST_OBJ_VIEW;
    if (strcmp(cname, "UIScreen") == 0) return HOST_OBJ_SCREEN;
    if (strcmp(cname, "UIDevice") == 0) return HOST_OBJ_DEVICE;
    if (strcmp(cname, "EAGLContext") == 0) return HOST_OBJ_EAGL_CTX;
    if (strcmp(cname, "CAEAGLLayer") == 0) return HOST_OBJ_EAGL_LAYER;
    if (strcmp(cname, "UIColor") == 0) return HOST_OBJ_COLOR;
    if (strcmp(cname, "UIFont") == 0) return HOST_OBJ_FONT;
    if (strcmp(cname, "UIImage") == 0) return HOST_OBJ_IMAGE;
    if (strcmp(cname, "UITouch") == 0) return HOST_OBJ_TOUCH;
    if (strcmp(cname, "UIAccelerometer") == 0) return HOST_OBJ_ACCEL;
    if (strcmp(cname, "UIAcceleration") == 0) return HOST_OBJ_ACCEL_EVENT;
    if (strcmp(cname, "NSTimer") == 0) return HOST_OBJ_TIMER;
    if (strcmp(cname, "NSURL") == 0) return HOST_OBJ_URL;
    if (strcmp(cname, "NSDate") == 0) return HOST_OBJ_DATE;
    if (strcmp(cname, "NSLocale") == 0) return HOST_OBJ_LOCALE;
    if (strcmp(cname, "NSLock") == 0 || strcmp(cname, "NSRecursiveLock") == 0) return HOST_OBJ_LOCK;
    if (strcmp(cname, "MPMoviePlayerController") == 0 || strcmp(cname, "MPMoviePlayerViewController") == 0) return HOST_OBJ_MOVIE;
    return HOST_OBJ_GENERIC;
}

static uint32_t lookup_guest_imp(uint8_t *mem, uint32_t cls_va, int is_class_method, const char *sel, uint32_t *out_owner_cls) {
    uint32_t cur = cls_va;
    int depth = 0;
    while (cur && depth < 16) {
        ObjcClassRec *rec = find_class_by_va(cur);
        if (rec && rec->is_internal) {
            uint32_t check_va = is_class_method ? ld4(mem, cur + 0) : cur;
            uint32_t data_va = ld4(mem, check_va + 16);
            if (data_va) {
                uint32_t bm = ld4(mem, data_va + 20);
                if (bm) {
                    uint32_t entsize = ld4(mem, bm + 0) & ~3u;
                    uint32_t cnt = ld4(mem, bm + 4);
                    for (uint32_t i = 0; i < cnt; i++) {
                        uint32_t m_va = bm + 8u + i * entsize;
                        uint32_t mname_va = ld4(mem, m_va + 0);
                        if (mname_va && strcmp((const char *)(mem + mname_va), sel) == 0) {
                            if (out_owner_cls) *out_owner_cls = cur;
                            return ld4(mem, m_va + 8);
                        }
                    }
                }
            }
        }
        cur = ld4(mem, cur + 4); /* superclass */
        depth++;
    }
    return 0;
}

/* Array/Dict helper ops */
static void arr_push(HostObj *a, uint32_t val_va) {
    if (!a) return;
    if (a->arr_count >= a->arr_cap) {
        a->arr_cap = a->arr_cap ? a->arr_cap * 2 : 16;
        a->arr = (uint32_t *)realloc(a->arr, a->arr_cap * sizeof(uint32_t));
    }
    host_retain_va(val_va);
    a->arr[a->arr_count++] = val_va;
}

static void dict_set(uint8_t *mem, HostObj *d, uint32_t k_va, uint32_t v_va) {
    if (!d) return;
    const char *ks = objc_rt_cstr(mem, k_va);
    for (uint32_t i = 0; i < d->dict_count; i++) {
        const char *es = objc_rt_cstr(mem, d->keys[i]);
        if ((ks && es && strcmp(ks, es) == 0) || d->keys[i] == k_va) {
            if (d->vals[i] != v_va) {
                host_retain_va(v_va);
                host_release_va(mem, d->vals[i]);
                d->vals[i] = v_va;
            }
            return;
        }
    }
    if (d->dict_count >= d->dict_cap) {
        d->dict_cap = d->dict_cap ? d->dict_cap * 2 : 16;
        d->keys = (uint32_t *)realloc(d->keys, d->dict_cap * sizeof(uint32_t));
        d->vals = (uint32_t *)realloc(d->vals, d->dict_cap * sizeof(uint32_t));
    }
    host_retain_va(k_va);
    host_retain_va(v_va);
    d->keys[d->dict_count] = k_va;
    d->vals[d->dict_count] = v_va;
    d->dict_count++;
}

static uint32_t dict_get(uint8_t *mem, HostObj *d, uint32_t k_va) {
    const char *ks = objc_rt_cstr(mem, k_va);
    for (uint32_t i = 0; i < d->dict_count; i++) {
        const char *es = objc_rt_cstr(mem, d->keys[i]);
        if ((ks && es && strcmp(ks, es) == 0) || d->keys[i] == k_va) {
            return d->vals[i];
        }
    }
    return 0;
}

/* Persist NSUserDefaults cleanly to userdata/Library/Preferences/defaults.txt */
static void defaults_save(uint8_t *mem, HostObj *d) {
    char hp[MAX_PATH];
    snprintf(hp, sizeof(hp), "%s\\Library\\Preferences\\defaults.txt", vfs_userdata_dir());
    FILE *fp = fopen(hp, "wb");
    if (!fp) return;
    for (uint32_t i = 0; i < d->dict_count; i++) {
        const char *ks = objc_rt_cstr(mem, d->keys[i]);
        if (!ks) continue;
        HostObj *vo = host_obj_from_va(d->vals[i]);
        if (!vo) {
            const char *cs = objc_rt_cstr(mem, d->vals[i]);
            if (cs) fprintf(fp, "S\t%s\t%s\n", ks, cs);
        } else if (vo->kind == HOST_OBJ_STRING) {
            fprintf(fp, "S\t%s\t%s\n", ks, vo->str ? vo->str : "");
        } else if (vo->kind == HOST_OBJ_NUMBER) {
            fprintf(fp, "N\t%s\t%.17g\n", ks, vo->num_val);
        }
    }
    fclose(fp);
}

static void defaults_load(uint8_t *mem, HostObj *d) {
    char hp[MAX_PATH];
    snprintf(hp, sizeof(hp), "%s\\Library\\Preferences\\defaults.txt", vfs_userdata_dir());
    FILE *fp = fopen(hp, "rb");
    if (!fp) return;
    char line[2048];
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        char *t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1++ = '\0';
        char *t2 = strchr(t1, '\t');
        if (!t2) continue;
        *t2++ = '\0';
        uint32_t kva = objc_rt_alloc_cfstr(mem, t1);
        if (line[0] == 'S') {
            uint32_t sva = objc_rt_alloc_cfstr(mem, t2);
            dict_set(mem, d, kva, sva);
            if (g_pool_top == 0) host_release_va(mem, sva);
        } else if (line[0] == 'N') {
            uint32_t ncls = ensure_ext_class(mem, "NSNumber");
            HostObj *no = create_host_obj(mem, ncls, "NSNumber", HOST_OBJ_NUMBER, 16);
            if (no) {
                no->num_val = atof(t2);
                dict_set(mem, d, kva, no->guest_va);
                if (g_pool_top == 0) host_release_va(mem, no->guest_va);
            }
        }
        if (g_pool_top == 0) host_release_va(mem, kva);
    }
    fclose(fp);
}

/* Format Objective-C NSString format strings (%@, %s, %d, %u, %f, %ld...) using guest args */
static void objc_format_string(uint8_t *mem, const char *fmt, uint32_t *args, int nargs, char *out, size_t cap) {
    size_t op = 0;
    int ai = 0;
    for (const char *p = fmt; *p && op + 1 < cap; ) {
        if (*p != '%') { out[op++] = *p++; continue; }
        p++;
        if (*p == '%') { out[op++] = '%'; p++; continue; }
        char spec[32]; int si = 0; spec[si++] = '%';
        while (*p && strchr("-+ #0123456789.lhLzjt", *p) && si < 28) spec[si++] = *p++;
        char conv = *p ? *p++ : '\0';
        spec[si++] = conv; spec[si] = '\0';
        uint32_t av = (ai < nargs) ? args[ai++] : 0;
        if (conv == '@') {
            const char *s = objc_rt_cstr(mem, av);
            if (!s) s = "(null)";
            int w = snprintf(out + op, cap - op, "%s", s);
            if (w > 0) op += (size_t)w;
        } else if (conv == 's') {
            const char *s = av ? (const char *)(mem + av) : "(null)";
            int w = snprintf(out + op, cap - op, spec, s);
            if (w > 0) op += (size_t)w;
        } else if (conv == 'f' || conv == 'F' || conv == 'g' || conv == 'G' || conv == 'e' || conv == 'E') {
            /* ARM varargs promotes float->double on 8-byte alignment; handle simplified pass */
            uint32_t av2 = (ai < nargs) ? args[ai++] : 0;
            uint64_t dv = ((uint64_t)av2 << 32) | av;
            double d = u64_to_f64(dv);
            int w = snprintf(out + op, cap - op, spec, d);
            if (w > 0) op += (size_t)w;
        } else if (conv) {
            int w = snprintf(out + op, cap - op, spec, av);
            if (w > 0) op += (size_t)w;
        }
        if (op >= cap) op = cap - 1;
    }
    out[op] = '\0';
}

/* Forward */
static void handle_host_msg(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                            int is_stret, uint32_t sret_va, uint32_t *args, int nargs);

static void register_external_cls_va(uint8_t *mem, uint32_t cls_va) {
    if (!cls_va || cls_va >= GUEST_MEM_SIZE - 32u) return;
    if (find_class_by_va(cls_va)) return;
    uint32_t meta_va = ld4(mem, cls_va + 0);
    uint32_t super_va = ld4(mem, cls_va + 4);
    uint32_t data_va = ld4(mem, cls_va + 16);
    if (!data_va || data_va >= GUEST_MEM_SIZE - 24u) return;
    uint32_t name_va = ld4(mem, data_va + 16);
    if (!name_va || name_va >= GUEST_MEM_SIZE - 128u) return;
    const char *cname = (const char *)(mem + name_va);
    if (!cname[0]) return;
    reg_class(cname, cls_va, meta_va, super_va, 32u, 0);
}

void objc_rt_init(uint8_t *mem) {
    if (g_mem == mem && g_num_classes > 0) return;
    g_mem = mem;
    g_num_classes = 0;

    /* 1. Register internal Mach-O ObjC2 classes from __DATA.__objc_classlist */
    for (uint32_t i = 0; i < OBJC_CLASSLIST_N; i++) {
        uint32_t cls_va = ld4(mem, OBJC_CLASSLIST_VA + i * 4u);
        uint32_t meta_va = ld4(mem, cls_va + 0);
        uint32_t super_va = ld4(mem, cls_va + 4);
        uint32_t data_va = ld4(mem, cls_va + 16);
        uint32_t inst_sz = ld4(mem, data_va + 8);
        uint32_t name_va = ld4(mem, data_va + 16);
        const char *cname = (const char *)(mem + name_va);
        reg_class(cname, cls_va, meta_va, super_va, inst_sz, 1);
    }

    /* 2. Discover bound external ObjC classes directly from Mach-O __objc_classrefs / __objc_superrefs and super pointers */
    uint32_t mh_magic = ld4(mem, 0x1000u);
    if (mh_magic == 0xfeedfaceu) {
        uint32_t ncmds = ld4(mem, 0x1000u + 16u);
        uint32_t cmd_va = 0x1000u + 28u;
        for (uint32_t ci = 0; ci < ncmds && ci < 64u; ci++) {
            uint32_t cmd = ld4(mem, cmd_va);
            uint32_t cmdsize = ld4(mem, cmd_va + 4u);
            if (cmd == 1u /* LC_SEGMENT */) {
                if (strncmp((const char *)(mem + cmd_va + 8u), "__DATA", 16) == 0) {
                    uint32_t nsects = ld4(mem, cmd_va + 48u);
                    uint32_t sec_va = cmd_va + 56u;
                    for (uint32_t si = 0; si < nsects && si < 64u; si++, sec_va += 68u) {
                        const char *sname = (const char *)(mem + sec_va);
                        if (strncmp(sname, "__objc_classrefs", 16) == 0 ||
                            strncmp(sname, "__objc_superrefs", 16) == 0) {
                            uint32_t addr = ld4(mem, sec_va + 32u);
                            uint32_t sz = ld4(mem, sec_va + 36u);
                            for (uint32_t off = 0; off + 4u <= sz; off += 4u) {
                                uint32_t p = ld4(mem, addr + off);
                                if (p >= 0x00600000u) register_external_cls_va(mem, p);
                            }
                        }
                    }
                }
            }
            if (cmdsize == 0) break;
            cmd_va += cmdsize;
        }
    }
    for (uint32_t i = 0; i < OBJC_CLASSLIST_N; i++) {
        uint32_t cls_va = ld4(mem, OBJC_CLASSLIST_VA + i * 4u);
        uint32_t super_va = ld4(mem, cls_va + 4u);
        if (super_va >= 0x00600000u) register_external_cls_va(mem, super_va);
    }

    /* 3. Ensure synthetic classes for Cocoa/UIKit helpers not referenced directly in __objc_classrefs */
    static const char *ext_names[] = {
        "NSObject", "NSAutoreleasePool", "NSBundle", "NSString", "NSMutableString",
        "NSData", "NSMutableData", "NSArray", "NSMutableArray", "NSDictionary", "NSMutableDictionary",
        "NSSet", "NSNumber", "NSDate", "NSDateFormatter", "NSNumberFormatter", "NSLocale",
        "NSUserDefaults", "NSFileManager", "NSNotificationCenter", "NSTimer", "NSRunLoop",
        "NSThread", "NSCharacterSet", "NSError", "NSNull", "NSURL", "NSURLRequest",
        "NSMutableURLRequest", "NSURLConnection", "NSURLCache", "NSHTTPCookie", "NSHTTPCookieStorage",
        "NSXMLParser", "NSAssertionHandler", "UIApplication", "UIWindow", "UIScreen", "UIDevice",
        "UIView", "UIViewController", "UIScrollView", "UITableView", "UITableViewCell",
        "UITableViewController", "UITextField", "UITextView", "UILabel", "UIButton", "UIControl",
        "UIColor", "UIFont", "UIImage", "UIImageView", "UIAccelerometer", "UIAcceleration",
        "UIAlertView", "UIActionSheet", "UIActivityIndicatorView", "UIBarButtonItem",
        "UINavigationBar", "UISearchBar", "UIWebView", "UIImagePickerController",
        "EAGLContext", "CAEAGLLayer", "CATransition", "CAMediaTimingFunction",
        "AVAudioSession", "CMMotionManager", "MPMoviePlayerController", "MPMoviePlayerViewController",
        "MPMusicPlayerController", "MPMediaLibrary", "MPMediaQuery", "MPMediaItemCollection",
        "SKPayment", "SKPaymentQueue", "SKProductsRequest", "GKSession", "GKPeerPickerController",
        "UITouch", "UIEvent", "NSLock", "NSRecursiveLock"
    };
    for (size_t i = 0; i < sizeof(ext_names) / sizeof(ext_names[0]); i++) {
        ensure_ext_class(mem, ext_names[i]);
    }
}

uint32_t objc_rt_msg_send(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                          uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    uint32_t args[4] = {a0, a1, a2, a3};
    c->r0 = self_va;
    c->r1 = intern_selector_va(mem, sel);
    c->r2 = a0; c->r3 = a1;
    handle_host_msg(c, mem, self_va, sel, 0, 0, args, 4);
    return c->r0;
}

static void invoke_guest_imp(Cpu *c, uint8_t *mem, uint32_t imp_va, uint32_t self_va, uint32_t sel_va,
                             int is_stret, uint32_t sret_va, uint32_t *args, int nargs) {
    Cpu sub = *c;
    if (is_stret) {
        sub.r0 = sret_va;
        sub.r1 = self_va;
        sub.r2 = sel_va;
        sub.r3 = (nargs > 0) ? args[0] : 0;
        if (nargs > 1) {
            sub.sp -= (uint32_t)((nargs - 1) * 4);
            for (int i = 1; i < nargs; i++) st4(mem, sub.sp + (uint32_t)(i - 1) * 4u, args[i]);
        }
    } else {
        sub.r0 = self_va;
        sub.r1 = sel_va;
        sub.r2 = (nargs > 0) ? args[0] : 0;
        sub.r3 = (nargs > 1) ? args[1] : 0;
        if (nargs > 2) {
            sub.sp -= (uint32_t)((nargs - 2) * 4);
            for (int i = 2; i < nargs; i++) st4(mem, sub.sp + (uint32_t)(i - 2) * 4u, args[i]);
        }
    }
    sub.lr = 0;
    call_target(&sub, mem, imp_va);
    c->r0 = sub.r0;
    c->r1 = sub.r1;
}

static void handle_objc_msg(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                            int is_stret, uint32_t sret_va, uint32_t *args, int nargs,
                            int try_guest, uint32_t search_cls);

static void handle_host_msg(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                            int is_stret, uint32_t sret_va, uint32_t *args, int nargs) {
    handle_objc_msg(c, mem, self_va, sel, is_stret, sret_va, args, nargs, 1, 0);
}

static void handle_objc_msg(Cpu *c, uint8_t *mem, uint32_t self_va, const char *sel,
                            int is_stret, uint32_t sret_va, uint32_t *args, int nargs,
                            int try_guest, uint32_t search_cls) {
    if (!self_va || !sel) { c->r0 = 0; return; }

    /* Check if receiver is a Class object */
    ObjcClassRec *cls_rec = search_cls ? NULL : find_class_by_va(self_va);
    if (cls_rec) {
        uint32_t imp = try_guest ? lookup_guest_imp(mem, cls_rec->cls_va, 1, sel, NULL) : 0;
        if (imp) {
            invoke_guest_imp(c, mem, imp, self_va, c->r1, is_stret, sret_va, args, nargs);
            return;
        }
        /* Class methods */
        if (strcmp(sel, "alloc") == 0 || strcmp(sel, "allocWithZone:") == 0 || strcmp(sel, "new") == 0) {
            if (cls_rec->is_internal) {
                uint32_t sz = cls_rec->inst_size < 16 ? 16 : cls_rec->inst_size;
                uint32_t obj = guest_calloc(mem, 1u, sz + 32u);
                st4(mem, obj, cls_rec->cls_va);
                HostObjKind hk = kind_for_guest_class(mem, cls_rec);
                if (hk != HOST_OBJ_GENERIC) {
                    attach_side_host_obj(obj, cls_rec->cls_va, cls_rec->name, hk);
                }
                c->r0 = obj;
                return;
            }
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, kind_for_class_name(cls_rec->name), 0);
            c->r0 = o ? o->guest_va : 0;
            return;
        }
        if (strcmp(sel, "sharedApplication") == 0) {
            if (!g_shared_app_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIApplication", HOST_OBJ_GENERIC, 0);
                g_shared_app_va = o ? o->guest_va : 0;
            }
            c->r0 = g_shared_app_va;
            return;
        }
        if (strcmp(sel, "mainBundle") == 0) {
            if (!g_main_bundle_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSBundle", HOST_OBJ_BUNDLE, 0);
                g_main_bundle_va = o ? o->guest_va : 0;
            }
            c->r0 = g_main_bundle_va;
            return;
        }
        if (strcmp(sel, "standardUserDefaults") == 0) {
            if (!g_std_defaults_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSUserDefaults", HOST_OBJ_DEFAULTS, 0);
                if (o) {
                    defaults_load(mem, o);
                    g_std_defaults_va = o->guest_va;
                }
            }
            c->r0 = g_std_defaults_va;
            return;
        }
        if (strcmp(sel, "mainScreen") == 0) {
            if (!g_main_screen_va) {
                int w = 1024, h = 768;
                gl_win32_get_size(&w, &h);
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIScreen", HOST_OBJ_SCREEN, 0);
                if (o) {
                    o->x = 0.0f; o->y = 0.0f; o->w = (float)w; o->h = (float)h;
                    g_main_screen_va = o->guest_va;
                }
            }
            c->r0 = g_main_screen_va;
            return;
        }
        if (strcmp(sel, "currentDevice") == 0) {
            if (!g_cur_device_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIDevice", HOST_OBJ_DEVICE, 0);
                g_cur_device_va = o ? o->guest_va : 0;
            }
            c->r0 = g_cur_device_va;
            return;
        }
        if (strcmp(sel, "defaultManager") == 0) {
            if (!g_file_mgr_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSFileManager", HOST_OBJ_GENERIC, 0);
                g_file_mgr_va = o ? o->guest_va : 0;
            }
            c->r0 = g_file_mgr_va;
            return;
        }
        if (strcmp(sel, "defaultCenter") == 0) {
            if (!g_notif_center_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSNotificationCenter", HOST_OBJ_GENERIC, 0);
                g_notif_center_va = o ? o->guest_va : 0;
            }
            c->r0 = g_notif_center_va;
            return;
        }
        if (strcmp(sel, "currentLocale") == 0 || strcmp(sel, "autoupdatingCurrentLocale") == 0) {
            if (!g_cur_locale_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSLocale", HOST_OBJ_LOCALE, 0);
                g_cur_locale_va = o ? o->guest_va : 0;
            }
            c->r0 = g_cur_locale_va;
            return;
        }
        if (strcmp(sel, "preferredLanguages") == 0) {
            HostObj *arr = create_host_obj(mem, ensure_ext_class(mem, "NSArray"), "NSArray", HOST_OBJ_ARRAY, 0);
            uint32_t en = objc_rt_alloc_cfstr(mem, "en");
            arr_push(arr, en);
            if (g_pool_top == 0) host_release_va(mem, en);
            c->r0 = arr ? host_autorelease_va(mem, arr->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "sharedAccelerometer") == 0) {
            if (!g_shared_accel_va) {
                HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIAccelerometer", HOST_OBJ_ACCEL, 0);
                g_shared_accel_va = o ? o->guest_va : 0;
            }
            c->r0 = g_shared_accel_va;
            return;
        }
        if (strcmp(sel, "sharedInstance") == 0 || strcmp(sel, "sharedAudioSession") == 0 || strcmp(sel, "iPodMusicPlayer") == 0 || strcmp(sel, "applicationMusicPlayer") == 0 || strcmp(sel, "defaultMediaLibrary") == 0 || strcmp(sel, "defaultQueue") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_GENERIC, 0);
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "setCurrentContext:") == 0) { g_eagl_ctx_va = nargs > 0 ? args[0] : 0; c->r0 = 1u; return; }
        if (strcmp(sel, "currentContext") == 0) { c->r0 = g_eagl_ctx_va; return; }
        if (strcmp(sel, "string") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, ""); return; }
        if (strcmp(sel, "stringWithUTF8String:") == 0 || strcmp(sel, "stringWithCString:encoding:") == 0 || strcmp(sel, "stringWithCString:") == 0) {
            c->r0 = objc_rt_alloc_cfstr(mem, args[0] ? guest_cstr(args[0]) : "");
            return;
        }
        if (strcmp(sel, "stringWithString:") == 0) {
            const char *s = objc_rt_cstr(mem, args[0]);
            c->r0 = objc_rt_alloc_cfstr(mem, s ? s : "");
            return;
        }
        if (strcmp(sel, "stringWithFormat:") == 0) {
            const char *fmt = objc_rt_cstr(mem, args[0]);
            char out[4096];
            objc_format_string(mem, fmt ? fmt : "", args + 1, nargs > 1 ? nargs - 1 : 0, out, sizeof(out));
            c->r0 = objc_rt_alloc_cfstr(mem, out);
            return;
        }
        if (strcmp(sel, "array") == 0 || strcmp(sel, "arrayWithCapacity:") == 0) {
            HostObj *a = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_ARRAY, 0);
            c->r0 = a ? host_autorelease_va(mem, a->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "arrayWithObject:") == 0) {
            HostObj *a = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_ARRAY, 0);
            if (a && args[0]) arr_push(a, args[0]);
            c->r0 = a ? host_autorelease_va(mem, a->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "arrayWithObjects:") == 0) {
            HostObj *a = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_ARRAY, 0);
            if (a) for (int i = 0; i < nargs && args[i] != 0; i++) arr_push(a, args[i]);
            c->r0 = a ? host_autorelease_va(mem, a->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "dictionary") == 0 || strcmp(sel, "dictionaryWithCapacity:") == 0) {
            HostObj *d = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_DICTIONARY, 0);
            c->r0 = d ? host_autorelease_va(mem, d->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "dictionaryWithObjectsAndKeys:") == 0) {
            HostObj *d = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_DICTIONARY, 0);
            if (d) for (int i = 0; i + 1 < nargs && args[i] != 0; i += 2) dict_set(mem, d, args[i + 1], args[i]);
            c->r0 = d ? host_autorelease_va(mem, d->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "data") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_DATA, 0);
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "dataWithBytes:length:") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, cls_rec->name, HOST_OBJ_DATA, 0);
            uint32_t len = args[1];
            if (o && args[0] && len) {
                o->blob = (uint8_t *)malloc(len);
                memcpy(o->blob, mem + args[0], len);
                o->blob_len = o->blob_cap = len;
                o->guest_blob_va = guest_malloc(mem, len);
                memcpy(mem + o->guest_blob_va, o->blob, len);
            }
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "numberWithInt:") == 0 || strcmp(sel, "numberWithInteger:") == 0 || strcmp(sel, "numberWithUnsignedInt:") == 0 || strcmp(sel, "numberWithBool:") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSNumber", HOST_OBJ_NUMBER, 0);
            if (o) o->num_val = (strcmp(sel, "numberWithUnsignedInt:") == 0) ? (double)args[0] : (double)(int32_t)args[0];
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "numberWithFloat:") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSNumber", HOST_OBJ_NUMBER, 0);
            if (o) o->num_val = (double)u32_to_f32(args[0]);
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "blackColor") == 0 || strcmp(sel, "whiteColor") == 0 || strcmp(sel, "clearColor") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIColor", HOST_OBJ_COLOR, 0);
            float v = (sel[0] == 'w') ? 1.0f : 0.0f;
            if (o) { o->r = v; o->g = v; o->b = v; o->a = (sel[0] == 'c') ? 0.0f : 1.0f; }
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "colorWithRed:green:blue:alpha:") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, "UIColor", HOST_OBJ_COLOR, 0);
            if (o) {
                o->r = u32_to_f32(args[0]); o->g = u32_to_f32(args[1]);
                o->b = u32_to_f32(args[2]); o->a = u32_to_f32(args[3]);
            }
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:") == 0) {
            HostObj *t = create_host_obj(mem, cls_rec->cls_va, "NSTimer", HOST_OBJ_TIMER, 0);
            if (t) {
                uint64_t dv = ((uint64_t)args[1] << 32) | args[0];
                t->interval = u64_to_f64(dv);
                t->target_va = args[2];
                t->sel_va = args[3];
                t->repeats = (nargs > 5 && args[5]) ? 1 : 0;
                if (g_num_timers < 32) g_timers[g_num_timers++] = t->guest_va;
            }
            c->r0 = t ? t->guest_va : 0;
            return;
        }
        if (strcmp(sel, "date") == 0 || strcmp(sel, "timeIntervalSinceReferenceDate") == 0) {
            HostObj *o = create_host_obj(mem, cls_rec->cls_va, "NSDate", HOST_OBJ_DATE, 0);
            c->r0 = o ? host_autorelease_va(mem, o->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "URLWithString:") == 0 || strcmp(sel, "fileURLWithPath:") == 0) {
            HostObj *u = create_host_obj(mem, cls_rec->cls_va, "NSURL", HOST_OBJ_URL, 0);
            const char *s = objc_rt_cstr(mem, args[0]);
            if (u) u->str = _strdup(s ? s : "");
            c->r0 = u ? host_autorelease_va(mem, u->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "respondsToSelector:") == 0) {
            const char *qsel = args[0] ? guest_cstr(args[0]) : "";
            if (strcmp(cls_rec->name, "MPMusicPlayerController") == 0 && strcmp(qsel, "iPodMusicPlayer") == 0) { c->r0 = 0; return; }
            if (strcmp(cls_rec->name, "UIScreen") == 0 && strcmp(qsel, "mainScreen") == 0) { c->r0 = 1; return; }
            c->r0 = 1;
            return;
        }
        c->r0 = 0;
        return;
    }

    /* Receiver is an instance */
    uint32_t isa = ld4(mem, self_va);
    uint32_t lookup_cls = search_cls ? search_cls : isa;
    if (isa == GUEST_CFSTR_ISA_VA) {
        /* Static __cfstring instance: delegate below to NSString instance handlers */
    } else if (try_guest && lookup_cls) {
        uint32_t owner_cls = 0;
        uint32_t imp = lookup_guest_imp(mem, lookup_cls, 0, sel, &owner_cls);
        if (imp) {
            invoke_guest_imp(c, mem, imp, self_va, c->r1, is_stret, sret_va, args, nargs);
            return;
        }
    }

    /* Host Cocoa/UIKit instance method dispatch */
    HostObj *obj = host_obj_from_va(self_va);
    const char *cf_str = (isa == GUEST_CFSTR_ISA_VA) ? objc_rt_cstr(mem, self_va) : NULL;

    if (strcmp(sel, "retain") == 0) { if (obj) obj->retain_count++; c->r0 = self_va; return; }
    if (strcmp(sel, "autorelease") == 0) { c->r0 = host_autorelease_va(mem, self_va); return; }
    if (strcmp(sel, "drain") == 0 || strcmp(sel, "release") == 0) {
        if (obj) host_release_va(mem, self_va);
        c->r0 = 0;
        return;
    }
    if (strcmp(sel, "dealloc") == 0) {
        if (obj) host_obj_free(mem, obj);
        c->r0 = 0;
        return;
    }
    if (strcmp(sel, "init") == 0) { c->r0 = self_va; return; }
    if (strcmp(sel, "self") == 0) { c->r0 = self_va; return; }
    if (strcmp(sel, "respondsToSelector:") == 0) {
        const char *qsel = args[0] ? guest_cstr(args[0]) : "";
        if (obj && obj->kind == HOST_OBJ_SCREEN && strcmp(qsel, "scale") == 0) { c->r0 = 1u; return; }
        if (obj && obj->kind == HOST_OBJ_MOVIE && (strcmp(qsel, "moviePlayer") == 0 || strcmp(qsel, "view") == 0)) { c->r0 = 1u; return; }
        if (isa && lookup_guest_imp(mem, isa, 0, qsel, NULL)) { c->r0 = 1u; return; }
        c->r0 = 0u;
        return;
    }

    /* NSString / CFString */
    if (cf_str || (obj && obj->kind == HOST_OBJ_STRING)) {
        const char *s = cf_str ? cf_str : (obj->str ? obj->str : "");
        if (strcmp(sel, "UTF8String") == 0 || strcmp(sel, "cStringUsingEncoding:") == 0) {
            if (cf_str) c->r0 = ld4(mem, self_va + 8);
            else {
                if (!obj->guest_blob_va) obj->guest_blob_va = guest_strdup(mem, s);
                c->r0 = obj->guest_blob_va;
            }
            return;
        }
        if (strcmp(sel, "length") == 0) { c->r0 = (uint32_t)strlen(s); return; }
        if (strcmp(sel, "initWithUTF8String:") == 0 || strcmp(sel, "initWithCString:encoding:") == 0) {
            free(obj->str);
            if (obj->guest_blob_va) guest_free(mem, obj->guest_blob_va);
            obj->str = _strdup(args[0] ? guest_cstr(args[0]) : "");
            obj->len = (uint32_t)strlen(obj->str);
            obj->guest_blob_va = guest_strdup(mem, obj->str);
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "initWithBytes:length:encoding:") == 0) {
            free(obj->str);
            if (obj->guest_blob_va) guest_free(mem, obj->guest_blob_va);
            uint32_t len = args[1];
            obj->str = (char *)malloc(len + 1);
            if (args[0] && len) memcpy(obj->str, mem + args[0], len);
            obj->str[len] = '\0';
            obj->len = len;
            obj->guest_blob_va = guest_strdup(mem, obj->str);
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "initWithString:") == 0) {
            const char *src = objc_rt_cstr(mem, args[0]);
            free(obj->str);
            if (obj->guest_blob_va) guest_free(mem, obj->guest_blob_va);
            obj->str = _strdup(src ? src : "");
            obj->len = (uint32_t)strlen(obj->str);
            obj->guest_blob_va = guest_strdup(mem, obj->str);
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "substringToIndex:") == 0) {
            uint32_t idx = args[0];
            size_t ls = strlen(s);
            if (idx > ls) idx = (uint32_t)ls;
            char *tmp = (char *)malloc(idx + 1);
            if (idx) memcpy(tmp, s, idx);
            tmp[idx] = '\0';
            c->r0 = objc_rt_alloc_cfstr(mem, tmp);
            free(tmp);
            return;
        }
        if (strcmp(sel, "rangeOfString:") == 0 || strcmp(sel, "rangeOfString:options:") == 0) {
            const char *ndl = args[0] ? objc_rt_cstr(mem, args[0]) : NULL;
            uint32_t options = (strcmp(sel, "rangeOfString:options:") == 0) ? args[1] : 0u;
            size_t ls = strlen(s), ln = ndl ? strlen(ndl) : 0;
            uint32_t loc = 0x7FFFFFFFu, len = 0;
            if (ndl) {
                const char *p = NULL;
                if (options & 4u /* NSBackwardsSearch */) {
                    if (ln == 0) p = s + ls;
                    else if (ln <= ls) {
                        for (size_t i = ls - ln + 1; i-- > 0; ) {
                            if (memcmp(s + i, ndl, ln) == 0) { p = s + i; break; }
                        }
                    }
                } else {
                    p = strstr(s, ndl);
                }
                if (p) { loc = (uint32_t)(p - s); len = (uint32_t)ln; }
            }
            if (is_stret && sret_va) {
                st4(mem, sret_va + 0u, loc);
                st4(mem, sret_va + 4u, len);
                c->r0 = sret_va;
            } else {
                c->r0 = loc;
                c->r1 = len;
            }
            return;
        }
        if (strcmp(sel, "lastPathComponent") == 0) {
            const char *sl = strrchr(s, '/');
            c->r0 = objc_rt_alloc_cfstr(mem, sl ? sl + 1 : s);
            return;
        }
        if (strcmp(sel, "pathExtension") == 0) {
            const char *sl = strrchr(s, '/');
            const char *dot = strrchr(sl ? sl + 1 : s, '.');
            c->r0 = objc_rt_alloc_cfstr(mem, dot ? dot + 1 : "");
            return;
        }
        if (strcmp(sel, "stringByDeletingPathExtension") == 0) {
            char *tmp = _strdup(s);
            const char *sl = strrchr(tmp, '/');
            char *dot = strrchr(sl ? sl + 1 : tmp, '.');
            if (dot) *dot = '\0';
            c->r0 = objc_rt_alloc_cfstr(mem, tmp);
            free(tmp);
            return;
        }
        if (strcmp(sel, "stringByAppendingPathExtension:") == 0) {
            const char *ext = args[0] ? objc_rt_cstr(mem, args[0]) : "";
            size_t cap = strlen(s) + (ext ? strlen(ext) : 0) + 4;
            char *buf = (char *)malloc(cap);
            snprintf(buf, cap, "%s.%s", s, ext ? ext : "");
            c->r0 = objc_rt_alloc_cfstr(mem, buf);
            free(buf);
            return;
        }
        if (strcmp(sel, "substringFromIndex:") == 0) {
            uint32_t idx = args[0];
            size_t ls = strlen(s);
            if (idx > ls) idx = (uint32_t)ls;
            c->r0 = objc_rt_alloc_cfstr(mem, s + idx);
            return;
        }
        if (strcmp(sel, "rangeOfString:options:range:") == 0) {
            /* fallback to plain search from beginning */
            const char *ndl = args[0] ? objc_rt_cstr(mem, args[0]) : NULL;
            const char *p = ndl ? strstr(s, ndl) : NULL;
            uint32_t loc = p ? (uint32_t)(p - s) : 0x7FFFFFFFu;
            uint32_t len = p ? (uint32_t)strlen(ndl) : 0u;
            if (is_stret && sret_va) { st4(mem, sret_va, loc); st4(mem, sret_va + 4u, len); c->r0 = sret_va; }
            else { c->r0 = loc; c->r1 = len; }
            return;
        }
        if (strcmp(sel, "stringByDeletingLastPathComponent") == 0) {
            char *tmp = _strdup(s);
            char *sl = strrchr(tmp, '/');
            if (sl && sl > tmp) *sl = '\0';
            else if (sl == tmp) tmp[1] = '\0';
            c->r0 = objc_rt_alloc_cfstr(mem, tmp);
            free(tmp);
            return;
        }
        if (strcmp(sel, "getCString:") == 0) {
            if (args[0]) strcpy((char *)(mem + args[0]), s);
            return;
        }
        if (strcmp(sel, "initWithFormat:") == 0) {
            const char *fmt = objc_rt_cstr(mem, args[0]);
            char out[4096];
            objc_format_string(mem, fmt ? fmt : "", args + 1, nargs > 1 ? nargs - 1 : 0, out, sizeof(out));
            free(obj->str);
            if (obj->guest_blob_va) guest_free(mem, obj->guest_blob_va);
            obj->str = _strdup(out);
            obj->len = (uint32_t)strlen(obj->str);
            obj->guest_blob_va = guest_strdup(mem, obj->str);
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "getCString:maxLength:encoding:") == 0) {
            if (args[0] && args[1]) {
                snprintf((char *)(mem + args[0]), args[1], "%s", s);
                c->r0 = 1u;
            } else c->r0 = 0u;
            return;
        }
        if (strcmp(sel, "isEqualToString:") == 0 || strcmp(sel, "isEqual:") == 0) {
            const char *o = objc_rt_cstr(mem, args[0]);
            c->r0 = (o && strcmp(s, o) == 0) ? 1u : 0u;
            return;
        }
        if (strcmp(sel, "hasPrefix:") == 0) {
            const char *p = objc_rt_cstr(mem, args[0]);
            c->r0 = (p && strncmp(s, p, strlen(p)) == 0) ? 1u : 0u;
            return;
        }
        if (strcmp(sel, "hasSuffix:") == 0) {
            const char *sf = objc_rt_cstr(mem, args[0]);
            size_t ls = strlen(s), lsf = sf ? strlen(sf) : 0;
            c->r0 = (sf && ls >= lsf && strcmp(s + ls - lsf, sf) == 0) ? 1u : 0u;
            return;
        }
        if (strcmp(sel, "stringByAppendingString:") == 0) {
            const char *a = objc_rt_cstr(mem, args[0]);
            size_t cap = strlen(s) + (a ? strlen(a) : 0) + 1;
            char *buf = (char *)malloc(cap);
            snprintf(buf, cap, "%s%s", s, a ? a : "");
            c->r0 = objc_rt_alloc_cfstr(mem, buf);
            free(buf);
            return;
        }
        if (strcmp(sel, "stringByAppendingPathComponent:") == 0) {
            const char *a = objc_rt_cstr(mem, args[0]);
            if (!a) a = "";
            size_t ls = strlen(s);
            int need_slash = (ls > 0 && s[ls - 1] != '/' && a[0] != '/');
            size_t cap = ls + strlen(a) + 4;
            char *buf = (char *)malloc(cap);
            snprintf(buf, cap, "%s%s%s", s, need_slash ? "/" : "", a);
            c->r0 = objc_rt_alloc_cfstr(mem, buf);
            free(buf);
            return;
        }
        if (strcmp(sel, "intValue") == 0 || strcmp(sel, "integerValue") == 0) { c->r0 = (uint32_t)atoi(s); return; }
        if (strcmp(sel, "floatValue") == 0) { c->r0 = f32_to_u32((float)atof(s)); return; }
        if (strcmp(sel, "boolValue") == 0) { c->r0 = (s[0] == 'Y' || s[0] == 'y' || s[0] == 'T' || s[0] == 't' || atoi(s) != 0) ? 1u : 0u; return; }
        if (strcmp(sel, "characterAtIndex:") == 0) { c->r0 = (args[0] < strlen(s)) ? (uint8_t)s[args[0]] : 0u; return; }
        if (strcmp(sel, "componentsSeparatedByString:") == 0) {
            const char *sep = objc_rt_cstr(mem, args[0]);
            HostObj *arr = create_host_obj(mem, ensure_ext_class(mem, "NSArray"), "NSArray", HOST_OBJ_ARRAY, 0);
            if (!arr) { c->r0 = 0; return; }
            if (!sep || !*sep) {
                arr_push(arr, self_va);
                c->r0 = host_autorelease_va(mem, arr->guest_va);
                return;
            }
            const char *cur = s;
            size_t slen = strlen(sep);
            while (1) {
                const char *hit = strstr(cur, sep);
                if (!hit) {
                    uint32_t sv = objc_rt_alloc_cfstr(mem, cur);
                    arr_push(arr, sv);
                    if (g_pool_top == 0) host_release_va(mem, sv);
                    break;
                }
                size_t chunk = (size_t)(hit - cur);
                char *tmp = (char *)malloc(chunk + 1);
                memcpy(tmp, cur, chunk); tmp[chunk] = '\0';
                uint32_t sv = objc_rt_alloc_cfstr(mem, tmp);
                arr_push(arr, sv);
                if (g_pool_top == 0) host_release_va(mem, sv);
                free(tmp);
                cur = hit + slen;
            }
            c->r0 = host_autorelease_va(mem, arr->guest_va);
            return;
        }
        c->r0 = 0;
        return;
    }

    if (!obj) { c->r0 = 0; return; }

    /* NSBundle */
    if (obj->kind == HOST_OBJ_BUNDLE) {
        if (strcmp(sel, "resourcePath") == 0 || strcmp(sel, "bundlePath") == 0) {
            c->r0 = objc_rt_alloc_cfstr(mem, "/Asphalt6.app");
            return;
        }
        if (strcmp(sel, "executablePath") == 0) {
            c->r0 = objc_rt_alloc_cfstr(mem, "/Asphalt6.app/Asphalt6");
            return;
        }
        if (strcmp(sel, "pathForResource:ofType:") == 0) {
            const char *rn = objc_rt_cstr(mem, args[0]);
            const char *rt = objc_rt_cstr(mem, args[1]);
            char buf[512];
            if (rt && *rt) snprintf(buf, sizeof(buf), "/Asphalt6.app/%s.%s", rn ? rn : "", rt);
            else snprintf(buf, sizeof(buf), "/Asphalt6.app/%s", rn ? rn : "");
            char host[MAX_PATH];
            vfs_resolve_path(buf, host, sizeof(host), 0);
            if (GetFileAttributesA(host) == INVALID_FILE_ATTRIBUTES) {
                if (rt && *rt) snprintf(buf, sizeof(buf), "/Asphalt6.app/data/%s.%s", rn ? rn : "", rt);
                else snprintf(buf, sizeof(buf), "/Asphalt6.app/data/%s", rn ? rn : "");
                vfs_resolve_path(buf, host, sizeof(host), 0);
                if (GetFileAttributesA(host) == INVALID_FILE_ATTRIBUTES) { c->r0 = 0; return; }
            }
            c->r0 = objc_rt_alloc_cfstr(mem, buf);
            return;
        }
        if (strcmp(sel, "objectForInfoDictionaryKey:") == 0) {
            const char *k = objc_rt_cstr(mem, args[0]);
            if (k && strcmp(k, "CFBundleVersion") == 0) c->r0 = objc_rt_alloc_cfstr(mem, "1.1.6");
            else if (k && strcmp(k, "CFBundleIdentifier") == 0) c->r0 = objc_rt_alloc_cfstr(mem, "com.gameloft.Asphalt6");
            else if (k && strcmp(k, "CFBundleDisplayName") == 0) c->r0 = objc_rt_alloc_cfstr(mem, "Asphalt 6");
            else c->r0 = objc_rt_alloc_cfstr(mem, "");
            return;
        }
        if (strcmp(sel, "infoDictionary") == 0) {
            HostObj *d = create_host_obj(mem, ensure_ext_class(mem, "NSDictionary"), "NSDictionary", HOST_OBJ_DICTIONARY, 0);
            if (d) {
                uint32_t k1 = objc_rt_alloc_cfstr(mem, "CFBundleVersion");
                uint32_t v1 = objc_rt_alloc_cfstr(mem, "1.1.6");
                uint32_t k2 = objc_rt_alloc_cfstr(mem, "CFBundleIdentifier");
                uint32_t v2 = objc_rt_alloc_cfstr(mem, "com.gameloft.Asphalt6");
                dict_set(mem, d, k1, v1);
                dict_set(mem, d, k2, v2);
                if (g_pool_top == 0) {
                    host_release_va(mem, k1); host_release_va(mem, v1);
                    host_release_va(mem, k2); host_release_va(mem, v2);
                }
            }
            c->r0 = d ? host_autorelease_va(mem, d->guest_va) : 0;
            return;
        }
    }

    /* NSUserDefaults */
    if (obj->kind == HOST_OBJ_DEFAULTS) {
        if (strcmp(sel, "objectForKey:") == 0) { c->r0 = dict_get(mem, obj, args[0]); return; }
        if (strcmp(sel, "stringForKey:") == 0) { c->r0 = dict_get(mem, obj, args[0]); return; }
        if (strcmp(sel, "integerForKey:") == 0 || strcmp(sel, "boolForKey:") == 0 || strcmp(sel, "floatForKey:") == 0) {
            uint32_t v = dict_get(mem, obj, args[0]);
            HostObj *no = v ? host_obj_from_va(v) : NULL;
            if (!no) { c->r0 = 0; return; }
            if (strcmp(sel, "floatForKey:") == 0) c->r0 = f32_to_u32((float)no->num_val);
            else if (strcmp(sel, "boolForKey:") == 0) c->r0 = (no->num_val != 0.0) ? 1u : 0u;
            else c->r0 = (uint32_t)(int32_t)no->num_val;
            return;
        }
        if (strcmp(sel, "setObject:forKey:") == 0) { dict_set(mem, obj, args[1], args[0]); return; }
        if (strcmp(sel, "setInteger:forKey:") == 0 || strcmp(sel, "setBool:forKey:") == 0 || strcmp(sel, "setFloat:forKey:") == 0) {
            HostObj *no = create_host_obj(mem, ensure_ext_class(mem, "NSNumber"), "NSNumber", HOST_OBJ_NUMBER, 0);
            if (no) {
                no->num_val = (strcmp(sel, "setFloat:forKey:") == 0) ? (double)u32_to_f32(args[0]) : (double)(int32_t)args[0];
                dict_set(mem, obj, args[1], no->guest_va);
                host_release_va(mem, no->guest_va);
            }
            return;
        }
        if (strcmp(sel, "synchronize") == 0) { defaults_save(mem, obj); c->r0 = 1u; return; }
    }

    /* NSArray / NSMutableArray / NSSet */
    if (obj->kind == HOST_OBJ_ARRAY) {
        if (strcmp(sel, "count") == 0) { c->r0 = obj->arr_count; return; }
        if (strcmp(sel, "objectAtIndex:") == 0) { c->r0 = (args[0] < obj->arr_count) ? obj->arr[args[0]] : 0u; return; }
        if (strcmp(sel, "addObject:") == 0) { arr_push(obj, args[0]); return; }
        if (strcmp(sel, "removeAllObjects") == 0) {
            for (uint32_t i = 0; i < obj->arr_count; i++) host_release_va(mem, obj->arr[i]);
            obj->arr_count = 0;
            return;
        }
        if (strcmp(sel, "allObjects") == 0) { c->r0 = self_va; return; }
        if (strcmp(sel, "anyObject") == 0) { c->r0 = obj->arr_count ? obj->arr[0] : 0u; return; }
        if (strcmp(sel, "countByEnumeratingWithState:objects:count:") == 0) {
            /* struct NSFastEnumerationState: state(4@0), itemsPtr(4@4), mutationsPtr(4@8) */
            uint32_t st_va = args[0];
            uint32_t state = ld4(mem, st_va + 0);
            if (state == 0 && obj->arr_count > 0) {
                uint32_t buf_va = args[1];
                uint32_t max_cnt = args[2];
                uint32_t n = obj->arr_count < max_cnt ? obj->arr_count : max_cnt;
                for (uint32_t i = 0; i < n; i++) st4(mem, buf_va + i * 4u, obj->arr[i]);
                st4(mem, st_va + 0, n);
                st4(mem, st_va + 4, buf_va);
                st4(mem, st_va + 8, st_va); /* non-NULL mutationsPtr */
                c->r0 = n;
            } else {
                c->r0 = 0;
            }
            return;
        }
    }

    /* NSDictionary / NSMutableDictionary */
    if (obj->kind == HOST_OBJ_DICTIONARY) {
        if (strcmp(sel, "count") == 0) { c->r0 = obj->dict_count; return; }
        if (strcmp(sel, "objectForKey:") == 0) { c->r0 = dict_get(mem, obj, args[0]); return; }
        if (strcmp(sel, "setObject:forKey:") == 0) { dict_set(mem, obj, args[1], args[0]); return; }
        if (strcmp(sel, "allKeys") == 0) {
            HostObj *a = create_host_obj(mem, ensure_ext_class(mem, "NSArray"), "NSArray", HOST_OBJ_ARRAY, 0);
            if (a) for (uint32_t i = 0; i < obj->dict_count; i++) arr_push(a, obj->keys[i]);
            c->r0 = a ? host_autorelease_va(mem, a->guest_va) : 0;
            return;
        }
    }

    /* NSData / NSMutableData */
    if (obj->kind == HOST_OBJ_DATA) {
        if (strcmp(sel, "bytes") == 0 || strcmp(sel, "mutableBytes") == 0) { c->r0 = obj->guest_blob_va; return; }
        if (strcmp(sel, "length") == 0) { c->r0 = obj->blob_len; return; }
        if (strcmp(sel, "setLength:") == 0) {
            uint32_t nlen = args[0];
            if (nlen > obj->blob_cap) {
                obj->guest_blob_va = guest_realloc(mem, obj->guest_blob_va, nlen);
                obj->blob_cap = nlen;
            }
            obj->blob_len = nlen;
            return;
        }
        if (strcmp(sel, "appendBytes:length:") == 0) {
            uint32_t src = args[0], len = args[1];
            if (src && len) {
                uint32_t new_len = obj->blob_len + len;
                if (new_len > obj->blob_cap) {
                    uint32_t ncap = obj->blob_cap ? obj->blob_cap * 2 : 256;
                    while (ncap < new_len) ncap *= 2;
                    obj->guest_blob_va = guest_realloc(mem, obj->guest_blob_va, ncap);
                    obj->blob_cap = ncap;
                }
                memcpy(mem + obj->guest_blob_va + obj->blob_len, mem + src, len);
                obj->blob_len = new_len;
            }
            return;
        }
    }

    /* NSNumber */
    if (obj->kind == HOST_OBJ_NUMBER) {
        if (strcmp(sel, "initWithInt:") == 0 || strcmp(sel, "initWithInteger:") == 0 || strcmp(sel, "initWithBool:") == 0) {
            obj->num_val = (double)(int32_t)args[0];
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "initWithFloat:") == 0) {
            obj->num_val = (double)u32_to_f32(args[0]);
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "intValue") == 0 || strcmp(sel, "integerValue") == 0) { c->r0 = (uint32_t)(int32_t)obj->num_val; return; }
        if (strcmp(sel, "unsignedIntValue") == 0) { c->r0 = (uint32_t)obj->num_val; return; }
        if (strcmp(sel, "floatValue") == 0) { c->r0 = f32_to_u32((float)obj->num_val); return; }
        if (strcmp(sel, "boolValue") == 0) { c->r0 = (obj->num_val != 0.0) ? 1u : 0u; return; }
    }

    /* UIScreen / UIWindow / UIView */
    if (obj->kind == HOST_OBJ_SCREEN || obj->kind == HOST_OBJ_WINDOW || obj->kind == HOST_OBJ_VIEW) {
        if (strcmp(sel, "bounds") == 0 || strcmp(sel, "frame") == 0 || strcmp(sel, "applicationFrame") == 0) {
            int w = 1024, h = 768;
            gl_win32_get_size(&w, &h);
            float rw = obj->w > 0 ? obj->w : (float)w;
            float rh = obj->h > 0 ? obj->h : (float)h;
            if (is_stret && sret_va) {
                st4(mem, sret_va + 0, f32_to_u32(0.0f));
                st4(mem, sret_va + 4, f32_to_u32(0.0f));
                st4(mem, sret_va + 8, f32_to_u32(rw));
                st4(mem, sret_va + 12, f32_to_u32(rh));
                c->r0 = sret_va;
            }
            return;
        }
        if (strcmp(sel, "scale") == 0 || strcmp(sel, "contentScaleFactor") == 0) {
            c->r0 = f32_to_u32(1.0f);
            return;
        }
        if (strcmp(sel, "initWithCoder:") == 0 || strcmp(sel, "initWithFrame:") == 0) {
            int w = 1024, h = 768;
            gl_win32_get_size(&w, &h);
            obj->w = (float)w; obj->h = (float)h;
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "layer") == 0) {
            if (!obj->layer_va) {
                HostObj *lo = create_host_obj(mem, ensure_ext_class(mem, "CAEAGLLayer"), "CAEAGLLayer", HOST_OBJ_EAGL_LAYER, 0);
                obj->layer_va = lo ? lo->guest_va : 0;
            }
            c->r0 = obj->layer_va;
            return;
        }
        if (strcmp(sel, "window") == 0) { c->r0 = g_main_window_va ? g_main_window_va : self_va; return; }
        if (strcmp(sel, "addSubview:") == 0) {
            if (!obj->subviews_va) {
                HostObj *ao = create_host_obj(mem, ensure_ext_class(mem, "NSMutableArray"), "NSMutableArray", HOST_OBJ_ARRAY, 0);
                obj->subviews_va = ao ? ao->guest_va : 0;
            }
            HostObj *sv = host_obj_from_va(obj->subviews_va);
            if (sv && args[0]) arr_push(sv, args[0]);
            return;
        }
        if (strcmp(sel, "subviews") == 0) {
            if (!obj->subviews_va) {
                HostObj *ao = create_host_obj(mem, ensure_ext_class(mem, "NSMutableArray"), "NSMutableArray", HOST_OBJ_ARRAY, 0);
                obj->subviews_va = ao ? ao->guest_va : 0;
            }
            c->r0 = obj->subviews_va;
            return;
        }
        if (strcmp(sel, "setContentScaleFactor:") == 0 || strcmp(sel, "setBackgroundColor:") == 0 || strcmp(sel, "setMultipleTouchEnabled:") == 0 || strcmp(sel, "makeKeyAndVisible") == 0 || strcmp(sel, "setHidden:") == 0 || strcmp(sel, "layoutSubviews") == 0 || strcmp(sel, "removeFromSuperview") == 0 || strcmp(sel, "setFrame:") == 0) {
            c->r0 = 0;
            return;
        }
        if (strncmp(sel, "initWith", 8) == 0) { c->r0 = self_va; return; }
    }

    /* NSURL */
    if (obj->kind == HOST_OBJ_URL) {
        if (strcmp(sel, "initFileURLWithPath:") == 0 || strcmp(sel, "initWithString:") == 0) {
            const char *s = objc_rt_cstr(mem, args[0]);
            free(obj->str);
            obj->str = _strdup(s ? s : "");
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "path") == 0 || strcmp(sel, "absoluteString") == 0) {
            c->r0 = objc_rt_alloc_cfstr(mem, obj->str ? obj->str : "");
            return;
        }
    }

    /* MPMoviePlayerController / MPMoviePlayerViewController */
    if (obj->kind == HOST_OBJ_MOVIE) {
        {
            const char *mlog = getenv("FF_OBJC_LOG");
            if (mlog && *mlog && *mlog != '0') {
                fprintf(stderr, "[MOVIE] self=0x%08x sel=%s arg0=0x%08x\n", self_va, sel, args[0]);
                fflush(stderr);
            }
        }
        if (strcmp(sel, "initWithContentURL:") == 0 || strcmp(sel, "init") == 0) {
            if (!obj->target_va) {
                HostObj *mo = create_host_obj(mem, ensure_ext_class(mem, "MPMoviePlayerController"), "MPMoviePlayerController", HOST_OBJ_MOVIE, 0);
                obj->target_va = mo ? mo->guest_va : 0;
            }
            if (!obj->layer_va) {
                HostObj *vo = create_host_obj(mem, ensure_ext_class(mem, "UIView"), "UIView", HOST_OBJ_VIEW, 0);
                obj->layer_va = vo ? vo->guest_va : 0;
            }
            g_pending_preload_movie_va = self_va;
            g_pending_finish_movie_va = self_va;
            c->r0 = self_va;
            return;
        }
        if (strcmp(sel, "moviePlayer") == 0) {
            if (!obj->target_va) {
                HostObj *mo = create_host_obj(mem, ensure_ext_class(mem, "MPMoviePlayerController"), "MPMoviePlayerController", HOST_OBJ_MOVIE, 0);
                obj->target_va = mo ? mo->guest_va : 0;
            }
            c->r0 = obj->target_va;
            return;
        }
        if (strcmp(sel, "view") == 0) {
            if (!obj->layer_va) {
                HostObj *vo = create_host_obj(mem, ensure_ext_class(mem, "UIView"), "UIView", HOST_OBJ_VIEW, 0);
                obj->layer_va = vo ? vo->guest_va : 0;
            }
            c->r0 = obj->layer_va;
            return;
        }
        if (strcmp(sel, "playbackState") == 0) { c->r0 = 0u; return; }
        if (strcmp(sel, "play") == 0) {
            g_pending_finish_movie_va = self_va;
            c->r0 = 0;
            return;
        }
        c->r0 = 0;
        return;
    }

    /* NSNotification */
    if (obj->kind == HOST_OBJ_NOTIF) {
        if (strcmp(sel, "object") == 0) { c->r0 = obj->target_va; return; }
        if (strcmp(sel, "userInfo") == 0) { c->r0 = obj->subviews_va; return; }
        if (strcmp(sel, "name") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, obj->str ? obj->str : ""); return; }
    }

    /* NSNotificationCenter */
    if (strcmp(obj->cls_name, "NSNotificationCenter") == 0) {
        if (strcmp(sel, "addObserver:selector:name:object:") == 0) {
            const char *nname = args[2] ? objc_rt_cstr(mem, args[2]) : "";
            const char *olog = getenv("FF_OBJC_LOG");
            if (olog && *olog && *olog != '0') {
                fprintf(stderr, "[NOTIF_ADD] obs=0x%08x sel=0x%08x('%s') name_va=0x%08x('%s') obj=0x%08x\n",
                        args[0], args[1], args[1] ? guest_cstr(args[1]) : "", args[2], nname ? nname : "NULL", args[3]);
                fflush(stderr);
            }
            for (int i = 0; i < MAX_OBSERVERS; i++) {
                if (!g_observers[i].in_use) {
                    g_observers[i].in_use = 1;
                    g_observers[i].observer_va = args[0];
                    g_observers[i].sel_va = args[1];
                    snprintf(g_observers[i].name, sizeof(g_observers[i].name), "%s", nname ? nname : "");
                    g_observers[i].filter_obj_va = args[3];
                    break;
                }
            }
            return;
        }
        if (strcmp(sel, "removeObserver:") == 0 || strcmp(sel, "removeObserver:name:object:") == 0) {
            const char *nname = (strcmp(sel, "removeObserver:name:object:") == 0 && args[1]) ? objc_rt_cstr(mem, args[1]) : NULL;
            fflush(stderr);
            for (int i = 0; i < MAX_OBSERVERS; i++) {
                if (g_observers[i].in_use && g_observers[i].observer_va == args[0]) {
                    if (!nname || strcmp(g_observers[i].name, nname) == 0) g_observers[i].in_use = 0;
                }
            }
            return;
        }
    }

    /* UIApplication */
    if (strcmp(obj->cls_name, "UIApplication") == 0) {
        if (strcmp(sel, "keyWindow") == 0) { c->r0 = g_main_window_va; return; }
        if (strcmp(sel, "statusBarOrientation") == 0) { c->r0 = 3u; return; }
        if (strcmp(sel, "beginIgnoringInteractionEvents") == 0 || strcmp(sel, "endIgnoringInteractionEvents") == 0) { c->r0 = 0; return; }
    }

    /* UIDevice */
    if (obj->kind == HOST_OBJ_DEVICE) {
        if (strcmp(sel, "model") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, "iPad"); return; }
        if (strcmp(sel, "systemName") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, "iPhone OS"); return; }
        if (strcmp(sel, "systemVersion") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, "4.3"); return; }
        if (strcmp(sel, "uniqueIdentifier") == 0) { c->r0 = objc_rt_alloc_cfstr(mem, "0123456789abcdef0123456789abcdef01234567"); return; }
        if (strcmp(sel, "orientation") == 0) { c->r0 = 3u; return; }
        if (strcmp(sel, "isMultitaskingSupported") == 0) { c->r0 = 1u; return; }
        c->r0 = 0; return;
    }

    /* EAGLContext */
    if (obj->kind == HOST_OBJ_EAGL_CTX) {
        if (strcmp(sel, "initWithAPI:") == 0 || strcmp(sel, "initWithAPI:sharegroup:") == 0) { c->r0 = self_va; return; }
        if (strcmp(sel, "sharegroup") == 0) {
            HostObj *sg = create_host_obj(mem, cls_rec ? cls_rec->cls_va : 0, "EAGLSharegroup", HOST_OBJ_GENERIC, 0);
            c->r0 = sg ? host_autorelease_va(mem, sg->guest_va) : 0;
            return;
        }
        if (strcmp(sel, "renderbufferStorage:fromDrawable:") == 0) {
            int w = 0, h = 0;
            gl_win32_bind_drawable_rbo(args[0], &w, &h);
            c->r0 = 1u;
            return;
        }
        if (strcmp(sel, "presentRenderbuffer:") == 0) {
            gl_win32_swap();
            c->r0 = 1u;
            return;
        }
    }

    /* UITouch */
    if (obj->kind == HOST_OBJ_TOUCH) {
        if (strcmp(sel, "locationInView:") == 0) {
            if (is_stret && sret_va) { st4(mem, sret_va + 0, f32_to_u32(obj->x)); st4(mem, sret_va + 4, f32_to_u32(obj->y)); c->r0 = sret_va; }
            return;
        }
        if (strcmp(sel, "previousLocationInView:") == 0) {
            if (is_stret && sret_va) { st4(mem, sret_va + 0, f32_to_u32(obj->px)); st4(mem, sret_va + 4, f32_to_u32(obj->py)); c->r0 = sret_va; }
            return;
        }
        if (strcmp(sel, "tapCount") == 0) { c->r0 = 1u; return; }
        if (strcmp(sel, "timestamp") == 0) {
            uint64_t dv = f64_to_u64((double)GetTickCount() / 1000.0);
            c->r0 = (uint32_t)dv;
            c->r1 = (uint32_t)(dv >> 32);
            return;
        }
        if (strcmp(sel, "phase") == 0) { c->r0 = (uint32_t)obj->tag; return; }
    }

    /* UIAccelerometer / UIAcceleration */
    if (obj->kind == HOST_OBJ_ACCEL) {
        if (strcmp(sel, "setDelegate:") == 0) { g_accel_delegate_va = args[0]; return; }
        c->r0 = 0; return;
    }
    if (obj->kind == HOST_OBJ_ACCEL_EVENT) {
        double v = (sel[0] == 'x') ? (double)g_tilt_x : ((sel[0] == 'y') ? (double)g_tilt_y : (double)g_tilt_z);
        uint64_t dv = f64_to_u64(v);
        c->r0 = (uint32_t)dv;
        c->r1 = (uint32_t)(dv >> 32);
        return;
    }

    /* NSTimer */
    if (obj->kind == HOST_OBJ_TIMER && strcmp(sel, "invalidate") == 0) {
        obj->repeats = 0;
        obj->target_va = 0;
        return;
    }

    /* NSFileManager */
    if (strcmp(obj->cls_name, "NSFileManager") == 0) {
        if (strcmp(sel, "fileExistsAtPath:") == 0 || strcmp(sel, "fileExistsAtPath:isDirectory:") == 0) {
            const char *p = objc_rt_cstr(mem, args[0]);
            char hp[MAX_PATH];
            DWORD attr = (p && vfs_resolve_path(p, hp, sizeof(hp), 0) == 0) ? GetFileAttributesA(hp) : INVALID_FILE_ATTRIBUTES;
            if (attr != INVALID_FILE_ATTRIBUTES) {
                if (strcmp(sel, "fileExistsAtPath:isDirectory:") == 0 && args[1]) {
                    mem[args[1]] = (attr & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
                }
                c->r0 = 1u;
            } else {
                c->r0 = 0u;
            }
            return;
        }
        if (strcmp(sel, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:") == 0) { c->r0 = 1u; return; }
    }

    /* Default fallback: allow init* / view controllers cleanly */
    if (strncmp(sel, "initWith", 8) == 0) { c->r0 = self_va; return; }
    if (strcmp(sel, "performSelectorOnMainThread:withObject:waitUntilDone:") == 0 && args[0]) {
        const char *qsel = guest_cstr(args[0]);
        objc_rt_msg_send(c, mem, self_va, qsel, args[1], 0, 0, 0);
        return;
    }
    c->r0 = 0;
}

static void post_notification(Cpu *c, uint8_t *mem, const char *name, uint32_t sender_va) {
    if (!name) return;
    const char *olog = getenv("FF_OBJC_LOG");
    if (olog && *olog && *olog != '0') {
        fprintf(stderr, "[NOTIF_POST] name='%s' sender=0x%08x\n", name, sender_va);
        fflush(stderr);
    }
    HostObj *n = create_host_obj(mem, ensure_ext_class(mem, "NSNotification"), "NSNotification", HOST_OBJ_NOTIF, 0);
    if (!n) return;
    n->str = _strdup(name);
    n->target_va = sender_va;
    HostObj *ui = create_host_obj(mem, ensure_ext_class(mem, "NSDictionary"), "NSDictionary", HOST_OBJ_DICTIONARY, 0);
    HostObj *rv = create_host_obj(mem, ensure_ext_class(mem, "NSNumber"), "NSNumber", HOST_OBJ_NUMBER, 0);
    if (rv) rv->num_val = 0.0; /* MPMovieFinishReasonPlaybackEnded */
    uint32_t rk = objc_rt_alloc_cfstr(mem, "MPMoviePlayerPlaybackDidFinishReasonUserInfoKey");
    if (ui && rv) dict_set(mem, ui, rk, rv->guest_va);
    if (g_pool_top == 0) host_release_va(mem, rk);
    if (rv) host_release_va(mem, rv->guest_va);
    n->subviews_va = ui ? ui->guest_va : 0;
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (g_observers[i].in_use &&
            (g_observers[i].name[0] == '\0' || strcmp(g_observers[i].name, name) == 0) &&
            (g_observers[i].filter_obj_va == 0 || g_observers[i].filter_obj_va == sender_va)) {
            const char *obs_sel = g_observers[i].sel_va ? guest_cstr(g_observers[i].sel_va) : NULL;
            if (obs_sel && g_observers[i].observer_va) {
                if (olog && *olog && *olog != '0') {
                    fprintf(stderr, "[NOTIF_CALL] name='%s' obs=0x%08x sel='%s'\n", name, g_observers[i].observer_va, obs_sel);
                    fflush(stderr);
                }
                objc_rt_msg_send(c, mem, g_observers[i].observer_va, obs_sel, n->guest_va, 0, 0, 0);
            }
        }
    }
    host_release_va(mem, n->guest_va);
}

static void extract_msg_args(Cpu *c, uint8_t *mem, int has_sret, uint32_t *args, int max_args) {
    if (has_sret) {
        args[0] = c->r3;
        for (int i = 1; i < max_args; i++) args[i] = ld4(mem, c->sp + (uint32_t)(i - 1) * 4u);
    } else {
        args[0] = c->r2;
        args[1] = c->r3;
        for (int i = 2; i < max_args; i++) args[i] = ld4(mem, c->sp + (uint32_t)(i - 2) * 4u);
    }
}

/* Input callbacks invoked during UIApplicationMain runloop */
#define MAX_TOUCH_SLOTS       16

static uint32_t g_touch_vas[MAX_TOUCH_SLOTS];

void objc_rt_on_touch(int phase, int pointer_id, float x, float y) {
    if (!g_mem || !g_glview_va) return;
    int slot = (pointer_id >= 0 && pointer_id < MAX_TOUCH_SLOTS) ? pointer_id : 0;
    HostObj *t = g_touch_vas[slot] ? host_obj_from_va(g_touch_vas[slot]) : NULL;
    if (!t) {
        t = create_host_obj(g_mem, ensure_ext_class(g_mem, "UITouch"), "UITouch", HOST_OBJ_TOUCH, 0);
        if (!t) return;
        g_touch_vas[slot] = t->guest_va;
    }
    if (phase == 0) {
        t->px = x; t->py = y; t->x = x; t->y = y;
    } else {
        t->px = t->x; t->py = t->y; t->x = x; t->y = y;
    }
    t->tag = phase;

    HostObj *set = create_host_obj(g_mem, ensure_ext_class(g_mem, "NSSet"), "NSSet", HOST_OBJ_ARRAY, 0);
    if (!set) return;
    arr_push(set, t->guest_va);
    const char *sel = (phase == 0) ? "touchesBegan:withEvent:" :
                      (phase == 1) ? "touchesMoved:withEvent:" : "touchesEnded:withEvent:";
    Cpu tmp = {0};
    tmp.sp = 0x1E7FF000u;
    objc_rt_msg_send(&tmp, g_mem, g_glview_va, sel, set->guest_va, 0, 0, 0);
    host_release_va(g_mem, set->guest_va);
}

/* Brake action state (keyboard or controller) for the authentic race brake-button bridge */
int objc_rt_key_brake_held(void) {
    return (g_key_down || g_key_brake) ? 1 : 0;
}

/* Asphalt 6 native GamePadManager action injection.
 * Game singleton global loaded by Game::GetApp() (0x000d8390 -> [0x006d51e4]);
 * GamePadManager sits at Game+0xc0.  GamePadEvt(down, mask, 0) sets pending
 * press/release pulses consumed by GamePadManager::ProcessGamePads each frame.
 * Action masks match Asphalt 6 eGamePadActions: 0x1 throttle, 0x2 brake,
 * 0x4 steer left, 0x8 steer right, 0x200 nitro. Camera uses the authentic
 * 3-mode HUD camera action (overrides_camera_cycle) instead of raw mask 0x40. */
#define GAME_SINGLETON_GLOBAL_VA 0x006D373Cu
#define FN_GAMEPAD_EVT_VA        0x000D60B8u

static void inject_gamepad_evt(int down, uint32_t mask) {
    if (!g_mem || !mask) return;
    uint32_t game = ld4(g_mem, GAME_SINGLETON_GLOBAL_VA);
    if (!game) return;
    Cpu tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.r0 = game + 0xc0u;
    tmp.r1 = down ? 1u : 0u;
    tmp.r2 = mask;
    tmp.r3 = 0u;
    tmp.sp = 0x1E7FF000u;
    tmp.lr = 0xDEADBEE0u;
    call_target(&tmp, g_mem, FN_GAMEPAD_EVT_VA);
}

/* Unified keyboard + controller action state. Controls bindings come from
 * runtime/controls.c (7 race actions with default keyboard + XInput/generic
 * controller bindings, persisted in controls.cfg). */
static int g_key_cam = 0;
static int g_prev_pad_throttle = 0, g_prev_pad_brake = 0, g_prev_pad_left = 0, g_prev_pad_right = 0;
static int g_prev_pad_nitro = 0;
static int g_prev_pause_act = 0;
static int g_ui_was_open = 0;

static void input_apply_state(void) {
    int ui_open = pc_ui_is_open();
    if (ui_open && !g_ui_was_open) controls_clear_keys();
    g_ui_was_open = ui_open;

    int prev_cam = g_key_cam;
    int t_left = 0, t_right = 0, t_up = 0, t_brake = 0, t_nitro = 0;
    int t_cam = 0, t_pause = 0;
    if (!ui_open) {
        t_left   = controls_action_down(CTRL_ACT_LEFT);
        t_right  = controls_action_down(CTRL_ACT_RIGHT);
        t_up     = controls_action_down(CTRL_ACT_THROTTLE);
        t_brake  = controls_action_down(CTRL_ACT_BRAKE);
        t_nitro  = controls_action_down(CTRL_ACT_NITRO);
        t_cam    = controls_action_down(CTRL_ACT_CAMERA);
        t_pause  = controls_action_down(CTRL_ACT_PAUSE);
    }
    g_key_left = t_left;
    g_key_right = t_right;
    g_key_up = t_up;
    g_key_down = t_brake;
    g_key_brake = t_brake;
    g_key_nitro = t_nitro;
    g_key_cam = t_cam;

    /* Mirror action state into the game's native GamePadManager action bits.
       Release/acquire only on edges; active bits persist between edges.
       Camera uses the authentic 3-mode HUD camera cycle (near/far/bumper)
       rather than GamePad mask 0x40, which cycles 40 raw camera presets. */
    {
        int cur_throttle = g_key_up ? 1 : 0;
        int cur_brake_pad = g_key_down ? 1 : 0;
        int cur_left_pad = g_key_left ? 1 : 0;
        int cur_right_pad = g_key_right ? 1 : 0;
        int cur_nitro_pad = g_key_nitro ? 1 : 0;
        if (cur_throttle != g_prev_pad_throttle) { inject_gamepad_evt(cur_throttle, 0x1u); g_prev_pad_throttle = cur_throttle; }
        if (cur_brake_pad != g_prev_pad_brake) { inject_gamepad_evt(cur_brake_pad, 0x2u); g_prev_pad_brake = cur_brake_pad; }
        if (cur_left_pad != g_prev_pad_left) { inject_gamepad_evt(cur_left_pad, 0x4u); g_prev_pad_left = cur_left_pad; }
        if (cur_right_pad != g_prev_pad_right) { inject_gamepad_evt(cur_right_pad, 0x8u); g_prev_pad_right = cur_right_pad; }
        if (cur_nitro_pad != g_prev_pad_nitro) { inject_gamepad_evt(cur_nitro_pad, 0x200u); g_prev_pad_nitro = cur_nitro_pad; }
        if (t_cam && !prev_cam) overrides_camera_cycle();
    }

    if (t_pause && !g_prev_pause_act) {
        overrides_race_pause_toggle();
    }
    g_prev_pause_act = t_pause;

    /* Accelerometer tilt bridge when the game is in tilt-steer mode.
       Keyboard/controller steering still goes through native GamePadManager. */
    g_tilt_y = (float)(g_key_right - g_key_left) * 0.55f;
    g_tilt_x = 0.0f;
}

void objc_rt_on_key(int vk, int down) {
    if (vk < 0) controls_clear_keys();
    else if (!down) controls_key_event(vk, 0);

    /* F3 PC DISPLAY overlay can also be reached through scripted input. */
    if (down && vk == VK_F3) { pc_ui_toggle(); input_apply_state(); return; }

    if (pc_ui_is_open()) {
        if (vk >= 0) pc_ui_handle_key((uint16_t)vk, down ? 1 : 0);
        input_apply_state();
        return;
    }
    if (vk >= 0 && down) controls_key_event(vk, 1);
    input_apply_state();
}

typedef struct {
    int kind; /* 1=touch, 2=key */
    uint32_t f0, f1;
    float wx, wy;
    int vk;
} ScriptCmd;

#define MAX_SCRIPT_CMDS 64
static ScriptCmd g_script_cmds[MAX_SCRIPT_CMDS];
static int g_num_script_cmds = 0;
static uint32_t g_last_script_frame = 0xFFFFFFFFu;

static int parse_vk_name(const char *s) {
    if (!s || !*s) return 0;
    if (_stricmp(s, "LEFT") == 0) return VK_LEFT;
    if (_stricmp(s, "RIGHT") == 0) return VK_RIGHT;
    if (_stricmp(s, "UP") == 0) return VK_UP;
    if (_stricmp(s, "DOWN") == 0) return VK_DOWN;
    if (_stricmp(s, "SPACE") == 0) return VK_SPACE;
    if (_stricmp(s, "SHIFT") == 0) return VK_SHIFT;
    if (_stricmp(s, "CTRL") == 0 || _stricmp(s, "CONTROL") == 0) return VK_CONTROL;
    if (_stricmp(s, "ALT") == 0) return VK_MENU;
    if (_stricmp(s, "ESC") == 0 || _stricmp(s, "ESCAPE") == 0) return VK_ESCAPE;
    if (_stricmp(s, "ENTER") == 0 || _stricmp(s, "RETURN") == 0) return VK_RETURN;
    if (_stricmp(s, "TAB") == 0) return VK_TAB;
    if (_stricmp(s, "BACKSPACE") == 0 || _stricmp(s, "BACK") == 0) return VK_BACK;
    if (_stricmp(s, "DELETE") == 0 || _stricmp(s, "DEL") == 0) return VK_DELETE;
    if (s[0] == 'F' || s[0] == 'f') {
        int fn = atoi(s + 1);
        if (fn >= 1 && fn <= 24) return VK_F1 + fn - 1;
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return (int)strtol(s, NULL, 16);
    if (s[1] == '\0') return toupper((unsigned char)s[0]);
    return (int)(unsigned char)s[0];
}

void objc_rt_set_script(const char *spec) {
    g_num_script_cmds = 0;
    g_last_script_frame = 0xFFFFFFFFu;
    if (!spec || !*spec) return;
    char *copy = _strdup(spec);
    if (!copy) return;
    char *tok = strtok(copy, ";");
    while (tok && g_num_script_cmds < MAX_SCRIPT_CMDS) {
        while (*tok == ' ') tok++;
        ScriptCmd cmd = {0};
        uint32_t f0 = 0, f1 = 0;
        float x = 0.0f, y = 0.0f;
        char kbuf[32] = {0};
        if (sscanf(tok, "tap@%u:%f,%f", &f0, &x, &y) == 3) {
            cmd.kind = 1; cmd.f0 = f0; cmd.f1 = f0 + 2; cmd.wx = x; cmd.wy = y;
            g_script_cmds[g_num_script_cmds++] = cmd;
        } else if (sscanf(tok, "hold@%u-%u:%f,%f", &f0, &f1, &x, &y) == 4) {
            cmd.kind = 1; cmd.f0 = f0; cmd.f1 = f1; cmd.wx = x; cmd.wy = y;
            g_script_cmds[g_num_script_cmds++] = cmd;
        } else if (sscanf(tok, "key@%u-%u:%31s", &f0, &f1, kbuf) == 3) {
            cmd.kind = 2; cmd.f0 = f0; cmd.f1 = f1; cmd.vk = parse_vk_name(kbuf);
            if (cmd.vk) g_script_cmds[g_num_script_cmds++] = cmd;
        }
        tok = strtok(NULL, ";");
    }
    free(copy);
}

static void pump_scripted_input(uint8_t *mem) {
    (void)mem;
    if (g_num_script_cmds == 0) return;
    uint32_t f = gl_win32_frame_count();
    if (f == g_last_script_frame) return;
    g_last_script_frame = f;
    for (int i = 0; i < g_num_script_cmds; i++) {
        const ScriptCmd *sc = &g_script_cmds[i];
        if (sc->kind == 1) {
            float vx = 0.0f, vy = 0.0f;
            gl_win32_design_to_guest(sc->wx, sc->wy, &vx, &vy);
            int action = -1;
            if (f == sc->f0) action = 0;
            else if (f > sc->f0 && f < sc->f1) action = 2;
            else if (f == sc->f1) action = 1;
            if (action >= 0) {
                /* Route scripted taps through the host overlay/pre-settings UI
                 * exactly like real window mouse events (design -> window px). */
                double wx = 0.0, wy = 0.0;
                asphalt6_design_to_win((double)sc->wx, (double)sc->wy, &wx, &wy);
                if (pc_ui_handle_mouse(action, 0, (int)(wx + 0.5), (int)(wy + 0.5))) continue;
                if (action == 0) objc_rt_on_touch(0, 1, vx, vy);
                else if (action == 2) objc_rt_on_touch(1, 1, vx, vy);
                else objc_rt_on_touch(2, 1, vx, vy);
            }
        } else if (sc->kind == 2) {
            if (f == sc->f0) objc_rt_on_key(sc->vk, 1);
            else if (f == sc->f1) objc_rt_on_key(sc->vk, 0);
        }
    }
}

static void pump_events_and_accel(uint8_t *mem) {
    pump_scripted_input(mem);
    controls_poll();
    input_apply_state();
    if (g_pending_preload_movie_va) {
        uint32_t mva = g_pending_preload_movie_va;
        g_pending_preload_movie_va = 0;
        Cpu tmp = {0};
        tmp.sp = 0x1E7EF000u;
        post_notification(&tmp, mem, "MPMoviePlayerContentPreloadDidFinishNotification", mva);
    }
    if (g_pending_finish_movie_va) {
        uint32_t mva = g_pending_finish_movie_va;
        g_pending_finish_movie_va = 0;
        Cpu tmp = {0};
        tmp.sp = 0x1E7EF000u;
        post_notification(&tmp, mem, "MPMoviePlayerPlaybackDidFinishNotification", mva);
    }
    if (g_accel_delegate_va) {
        if (!g_accel_event_va) {
            HostObj *ev = create_host_obj(mem, ensure_ext_class(mem, "UIAcceleration"), "UIAcceleration", HOST_OBJ_ACCEL_EVENT, 0);
            g_accel_event_va = ev ? ev->guest_va : 0;
        }
        if (g_accel_event_va) {
            Cpu tmp = {0};
            tmp.sp = 0x1E7EF000u;
            objc_rt_msg_send(&tmp, mem, g_accel_delegate_va, "accelerometer:didAccelerate:", g_shared_accel_va, g_accel_event_va, 0, 0);
        }
    }
}

static void pump_timers_and_input(Cpu *c, uint8_t *mem) {
    pump_events_and_accel(mem);
    for (uint32_t i = 0; i < g_num_timers; i++) {
        HostObj *to = host_obj_from_va(g_timers[i]);
        if (to && to->target_va && to->sel_va) {
            const char *tsel = (const char *)(mem + to->sel_va);
            objc_rt_msg_send(c, mem, to->target_va, tsel, to->guest_va, 0, 0, 0);
        }
    }
}

static void run_uiapplication_main(Cpu *c, uint8_t *mem) {
    /* 1. Ensure singletons + instantiate MainWindow.nib graph (UIWindow -> EAGLView -> Asphalt6AppDelegate) */
    objc_rt_msg_send(c, mem, objc_rt_find_class("UIApplication"), "sharedApplication", 0, 0, 0, 0);
    objc_rt_msg_send(c, mem, objc_rt_find_class("NSBundle"), "mainBundle", 0, 0, 0, 0);
    objc_rt_msg_send(c, mem, objc_rt_find_class("UIScreen"), "mainScreen", 0, 0, 0, 0);

    int w = 1024, h = 768;
    gl_win32_get_size(&w, &h);

    uint32_t del_cls = objc_rt_find_class("Asphalt6AppDelegate");
    g_app_delegate_va = objc_rt_msg_send(c, mem, del_cls, "alloc", 0, 0, 0, 0);
    g_app_delegate_va = objc_rt_msg_send(c, mem, g_app_delegate_va, "init", 0, 0, 0, 0);

    uint32_t win_cls = objc_rt_find_class("UIWindow");
    g_main_window_va = objc_rt_msg_send(c, mem, win_cls, "alloc", 0, 0, 0, 0);
    g_main_window_va = objc_rt_msg_send(c, mem, g_main_window_va, "init", 0, 0, 0, 0);
    HostObj *wo = host_obj_from_va(g_main_window_va);
    if (wo) { wo->w = (float)w; wo->h = (float)h; }

    uint32_t glv_cls = objc_rt_find_class("EAGLView");
    g_glview_va = objc_rt_msg_send(c, mem, glv_cls, "alloc", 0, 0, 0, 0);
    uint32_t coder_cls = ensure_ext_class(mem, "NSCoder");
    HostObj *coder_obj = create_host_obj(mem, coder_cls, "NSCoder", HOST_OBJ_CODER, 0);
    uint32_t coder_va = coder_obj ? coder_obj->guest_va : 0;
    g_glview_va = objc_rt_msg_send(c, mem, g_glview_va, "initWithCoder:", coder_va, 0, 0, 0);
    host_release_va(mem, coder_va);
    if (!g_glview_va) {
        fprintf(stderr, "FATAL: [EAGLView initWithCoder:] returned nil\n");
        exit(1);
    }

    /* Wire MainWindow.nib outlets */
    objc_rt_msg_send(c, mem, g_main_window_va, "addSubview:", g_glview_va, 0, 0, 0);
    objc_rt_msg_send(c, mem, g_app_delegate_va, "setWindow:", g_main_window_va, 0, 0, 0);
    objc_rt_msg_send(c, mem, g_app_delegate_va, "setGlView:", g_glview_va, 0, 0, 0);
    objc_rt_msg_send(c, mem, g_main_window_va, "makeKeyAndVisible", 0, 0, 0, 0);

    /* Launch app delegate & layout EAGLView (creates framebuffer) */
    objc_rt_msg_send(c, mem, g_glview_va, "layoutSubviews", 0, 0, 0, 0);
    objc_rt_msg_send(c, mem, g_app_delegate_va, "application:didFinishLaunchingWithOptions:", g_shared_app_va, 0, 0, 0);
    objc_rt_msg_send(c, mem, g_app_delegate_va, "applicationDidBecomeActive:", g_shared_app_va, 0, 0, 0);

    /* Run loop */
    while (gl_win32_poll_events(objc_rt_on_touch, objc_rt_on_key)) {
        pump_timers_and_input(c, mem);
        Sleep(1);
    }
    objc_rt_msg_send(c, mem, g_app_delegate_va, "applicationWillTerminate:", g_shared_app_va, 0, 0, 0);
    c->r0 = 0;
}

int objc_rt_dispatch(Cpu *c, uint8_t *mem, const char *sym) {
    if (strcmp(sym, "_objc_msgSend") == 0) {
        uint32_t self_va = c->r0;
        const char *sel = c->r1 ? (const char *)(mem + c->r1) : "";
        uint32_t args[12] = {0};
        extract_msg_args(c, mem, 0, args, 12);
        handle_host_msg(c, mem, self_va, sel, 0, 0, args, 12);
        return 1;
    }
    if (strcmp(sym, "_objc_msgSend_stret") == 0) {
        uint32_t sret_va = c->r0;
        uint32_t self_va = c->r1;
        uint32_t sel_va = c->r2;
        const char *sel = sel_va ? (const char *)(mem + sel_va) : "";
        uint32_t args[10] = {0};
        extract_msg_args(c, mem, 1, args, 10);
        c->r1 = sel_va;
        handle_host_msg(c, mem, self_va, sel, 1, sret_va, args, 10);
        return 1;
    }
    if (strcmp(sym, "_objc_msgSendSuper2") == 0) {
        uint32_t sup_va = c->r0;
        uint32_t self_va = sup_va ? ld4(mem, sup_va + 0) : 0;
        uint32_t cur_cls = sup_va ? ld4(mem, sup_va + 4) : 0;
        uint32_t super_cls = cur_cls ? ld4(mem, cur_cls + 4) : 0;
        const char *sel = c->r1 ? (const char *)(mem + c->r1) : "";
        uint32_t args[12] = {0};
        extract_msg_args(c, mem, 0, args, 12);
        if (super_cls) {
            handle_objc_msg(c, mem, self_va, sel, 0, 0, args, 12, 1, super_cls);
        } else {
            handle_objc_msg(c, mem, self_va, sel, 0, 0, args, 12, 0, 0);
        }
        return 1;
    }
    if (strcmp(sym, "_objc_enumerationMutation") == 0) { return 1; }
    if (strcmp(sym, "_objc_sync_enter") == 0 || strcmp(sym, "_objc_sync_exit") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_objc_begin_catch") == 0) { c->r0 = c->r0; return 1; }
    if (strcmp(sym, "_objc_end_catch") == 0) { return 1; }
    if (strcmp(sym, "_objc_setProperty") == 0) {
        /* _objc_setProperty(id self, SEL _cmd, ptrdiff_t offset, id newValue, BOOL atomic, signed char shouldCopy) */
        uint32_t self_va = c->r0;
        uint32_t offset = c->r2;
        uint32_t new_val = c->r3;
        if (self_va) st4(mem, self_va + offset, new_val);
        return 1;
    }
    if (strcmp(sym, "_objc_copyStruct") == 0) {
        uint32_t dst = c->r0, src = c->r1, sz = c->r2;
        if (dst && src && sz) memcpy(mem + dst, mem + src, sz);
        return 1;
    }
    if (strcmp(sym, "_UIApplicationMain") == 0) {
        run_uiapplication_main(c, mem);
        return 1;
    }
    if (strcmp(sym, "_NSClassFromString") == 0) {
        const char *nm = objc_rt_cstr(mem, c->r0);
        c->r0 = nm ? objc_rt_find_class(nm) : 0;
        return 1;
    }
    if (strcmp(sym, "_NSLog") == 0) {
        const char *fmt = objc_rt_cstr(mem, c->r0);
        if (fmt) {
            uint32_t args[6] = {c->r1, c->r2, c->r3, ld4(mem, c->sp), ld4(mem, c->sp + 4), ld4(mem, c->sp + 8)};
            char buf[2048];
            objc_format_string(mem, fmt, args, 6, buf, sizeof(buf));
            fprintf(stderr, "[NSLog] %s\n", buf);
        }
        return 1;
    }
    if (strcmp(sym, "_NSSearchPathForDirectoriesInDomains") == 0) {
        HostObj *a = create_host_obj(mem, ensure_ext_class(mem, "NSArray"), "NSArray", HOST_OBJ_ARRAY, 0);
        uint32_t dv = objc_rt_alloc_cfstr(mem, "/var/mobile/Applications/Asphalt6/Documents");
        if (a) arr_push(a, dv);
        if (g_pool_top == 0) host_release_va(mem, dv);
        c->r0 = a ? host_autorelease_va(mem, a->guest_va) : 0;
        return 1;
    }
    /* CoreFoundation helpers */
    if (strcmp(sym, "_CFBundleGetMainBundle") == 0) {
        if (!g_main_bundle_va) {
            HostObj *bo = create_host_obj(mem, ensure_ext_class(mem, "NSBundle"), "NSBundle", HOST_OBJ_BUNDLE, 0);
            g_main_bundle_va = bo ? bo->guest_va : 0;
        }
        c->r0 = g_main_bundle_va;
        return 1;
    }
    if (strcmp(sym, "_CFBundleGetValueForInfoDictionaryKey") == 0) {
        c->r0 = objc_rt_msg_send(c, mem, c->r0, "objectForInfoDictionaryKey:", c->r1, 0, 0, 0);
        return 1;
    }
    if (strcmp(sym, "_CFArrayCreateMutable") == 0) {
        HostObj *a = create_host_obj(mem, ensure_ext_class(mem, "NSMutableArray"), "NSMutableArray", HOST_OBJ_ARRAY, 0);
        c->r0 = a ? a->guest_va : 0;
        return 1;
    }
    if (strcmp(sym, "_CFArrayGetCount") == 0) {
        HostObj *a = host_obj_from_va(c->r0);
        c->r0 = (a && a->kind == HOST_OBJ_ARRAY) ? a->arr_count : 0;
        return 1;
    }
    if (strcmp(sym, "_CFArrayGetValueAtIndex") == 0) {
        HostObj *a = host_obj_from_va(c->r0);
        c->r0 = (a && a->kind == HOST_OBJ_ARRAY && c->r1 < a->arr_count) ? a->arr[c->r1] : 0;
        return 1;
    }
    if (strcmp(sym, "_CFArrayAppendValue") == 0) {
        HostObj *a = host_obj_from_va(c->r0);
        if (a && a->kind == HOST_OBJ_ARRAY) arr_push(a, c->r1);
        return 1;
    }
    if (strcmp(sym, "_CFArrayRemoveAllValues") == 0) {
        HostObj *a = host_obj_from_va(c->r0);
        if (a && a->kind == HOST_OBJ_ARRAY) {
            for (uint32_t i = 0; i < a->arr_count; i++) host_release_va(mem, a->arr[i]);
            a->arr_count = 0;
        }
        return 1;
    }
    if (strcmp(sym, "_CFDictionaryGetValue") == 0) {
        HostObj *d = host_obj_from_va(c->r0);
        c->r0 = (d && d->kind == HOST_OBJ_DICTIONARY) ? dict_get(mem, d, c->r1) : 0;
        return 1;
    }
    if (strcmp(sym, "_CFNumberGetValue") == 0) {
        HostObj *no = host_obj_from_va(c->r0);
        uint32_t type = c->r1, out_va = c->r2;
        if (no && no->kind == HOST_OBJ_NUMBER && out_va) {
            if (type == 12 /* kCFNumberFloatType */ || type == 5) st4(mem, out_va, f32_to_u32((float)no->num_val));
            else if (type == 13 || type == 6) st8(mem, out_va, f64_to_u64(no->num_val));
            else st4(mem, out_va, (uint32_t)(int32_t)no->num_val);
            c->r0 = 1u;
        } else c->r0 = 0u;
        return 1;
    }
    if (strcmp(sym, "_CFRelease") == 0) { host_release_va(mem, c->r0); return 1; }
    if (strcmp(sym, "_CFRunLoopRunInMode") == 0) {
        if (!gl_win32_poll_events(objc_rt_on_touch, objc_rt_on_key)) {
            audio_win32_shutdown();
            gl_win32_shutdown();
            exit(0);
        }
        pump_events_and_accel(mem);
        c->r0 = 2u; /* kCFRunLoopRunStopped */
        return 1;
    }
    return 0;
}
