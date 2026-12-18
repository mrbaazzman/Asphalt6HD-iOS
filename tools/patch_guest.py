"""Build flat guest Mach-O image (build/guest.bin) and synthetic dyld/ABI data bindings."""
from __future__ import annotations

import json
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MACHO_PATH = os.path.join(ROOT, "analysis", "work", "asphalt6_armv7.macho")
CENSUS_JSON = os.path.join(ROOT, "analysis", "reports", "macho-census.json")
OUT_BIN = os.path.join(ROOT, "build", "guest.bin")
OUT_MANIFEST = os.path.join(ROOT, "build", "gen", "guest_binds.json")
OUT_IMP_HEADER = os.path.join(ROOT, "build", "gen", "guest_imports.h")

GUEST_IMAGE_END = 0x0074A000
SYN_BASE = 0x00750000
SYN_END = 0x00800000
IMP_SENTINEL_BASE = 0xFE000000

# Symbols bound into vtables/nl_ptrs as code/function pointers rather than data objects
BIND_FUNC_SYMS = {
    "___cxa_pure_virtual",
    "___gxx_personality_sj0",
    "___objc_personality_v0",
    "__ZNSdD0Ev", "__ZNSdD1Ev",
    "__ZNSiD0Ev", "__ZNSiD1Ev",
    "__ZNSoD0Ev", "__ZNSoD1Ev",
    "__ZNSt15basic_streambufIcSt11char_traitsIcEE4syncEv",
    "__ZNSt15basic_streambufIcSt11char_traitsIcEE5imbueERKSt6locale",
    "__ZNSt15basic_streambufIcSt11char_traitsIcEE5uflowEv",
    "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsgetnEPci",
    "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsputnEPKci",
    "__ZThn8_NSdD0Ev", "__ZThn8_NSdD1Ev",
    "__ZTv0_n12_NSdD0Ev", "__ZTv0_n12_NSdD1Ev",
    "__ZTv0_n12_NSiD0Ev", "__ZTv0_n12_NSiD1Ev",
    "__ZTv0_n12_NSoD0Ev", "__ZTv0_n12_NSoD1Ev",
    "__ZnamRKSt9nothrow_t",
    "__Znam", "__Znwm", "__ZdaPv", "__ZdlPv",
    "_glDiscardFramebufferEXT",
    "_glRenderbufferStorageMultisampleAPPLE",
    "_glResolveMultisampleFramebufferAPPLE",
    "_ABPersonComparePeopleByName",
    "dyld_stub_binder",
}


class Arena:
    def __init__(self, buf: bytearray, cursor: int) -> None:
        self.buf = buf
        self.cur = cursor

    def alloc(self, size: int, align: int = 4) -> int:
        self.cur = (self.cur + align - 1) & ~(align - 1)
        va = self.cur
        self.cur += size
        if self.cur > len(self.buf):
            raise RuntimeError("Synthetic guest arena exhausted")
        return va

    def write_bytes(self, va: int, b: bytes) -> None:
        self.buf[va : va + len(b)] = b

    def write_u32(self, va: int, v: int) -> None:
        struct.pack_into("<I", self.buf, va, v & 0xFFFFFFFF)

    def write_cstr(self, s: str) -> int:
        b = s.encode("utf-8") + b"\x00"
        va = self.alloc(len(b), align=4)
        self.write_bytes(va, b)
        return va


def init_darwin_runelocale(buf: bytearray, va: int) -> None:
    """Populate Apple/Darwin _RuneLocale table for BSD <ctype.h> inline macros."""
    # _RuneLocale (32-bit ARM): magic[8], encoding[32], __sgetrune, __sputrune, __invalid_rune,
    # __runetype[256] at +0x34? Wait: check exact ARM Darwin sizeof header = 0x34:
    # magic[8](0), encoding[32](8), sget(40), sput(44), invalid(48) -> __runetype[256] @ 0x34, __maplower @ 0x434, __mapupper @ 0x834!
    buf[va : va + 8] = b"RuneMagi"
    # _CTYPE bitflags on Darwin/FreeBSD:
    # A=0x0100, C=0x0200, D=0x0400, G=0x0800, L=0x1000, P=0x2000, S=0x4000, U=0x8000, X=0x10000, B=0x20000, R=0x40000, I=0x80000
    CT_A, CT_C, CT_D, CT_G, CT_L, CT_P, CT_S, CT_U, CT_X, CT_B, CT_R = (
        0x0100, 0x0200, 0x0400, 0x0800, 0x1000, 0x2000, 0x4000, 0x8000, 0x10000, 0x20000, 0x40000
    )
    runetype_off = va + 0x34
    maplower_off = va + 0x434
    mapupper_off = va + 0x834
    for ch in range(256):
        flags = ch & 0xFF  # hex digit weight / width flags in low byte
        if ch in (9, 10, 11, 12, 13, 32):
            flags |= CT_S
        if ch in (9, 32):
            flags |= CT_B
        if ch < 32 or ch == 127:
            flags |= CT_C
        if 32 <= ch < 127:
            flags |= CT_R
        if 33 <= ch < 127:
            flags |= CT_G
        if ord("0") <= ch <= ord("9"):
            flags |= CT_D | CT_X
        elif ord("A") <= ch <= ord("Z"):
            flags |= CT_A | CT_U
            if ch <= ord("F"):
                flags |= CT_X
        elif ord("a") <= ch <= ord("z"):
            flags |= CT_A | CT_L
            if ch <= ord("f"):
                flags |= CT_X
        elif 33 <= ch < 127:
            flags |= CT_P
        struct.pack_into("<I", buf, runetype_off + ch * 4, flags)
        lo = ch + 32 if ord("A") <= ch <= ord("Z") else ch
        up = ch - 32 if ord("a") <= ch <= ord("z") else ch
        struct.pack_into("<i", buf, maplower_off + ch * 4, lo)
        struct.pack_into("<i", buf, mapupper_off + ch * 4, up)


def main() -> int:
    mc = json.load(open(CENSUS_JSON, encoding="utf-8"))
    macho = open(MACHO_PATH, "rb").read()
    guest = bytearray(SYN_END)

    # Copy file-backed Mach-O segments at exact virtual addresses
    for seg in mc["segs"]:
        if seg["filesize"] > 0 and seg["name"] in ("__TEXT", "__DATA"):
            fo = seg["fileoff"]
            sz = seg["filesize"]
            va = seg["vmaddr"]
            guest[va : va + sz] = macho[fo : fo + sz]

    arena = Arena(guest, SYN_BASE)

    # Fixed runtime guest objects
    cfstr_isa_va = arena.alloc(64, 16)
    arena.write_cstr("NSConstantString")

    empty_cache_va = arena.alloc(16, 4)
    empty_vtable_va = arena.alloc(16, 4)

    def make_cfstring(text: str) -> int:
        cstr_va = arena.write_cstr(text)
        obj_va = arena.alloc(16, 4)
        arena.write_u32(obj_va + 0, cfstr_isa_va)
        arena.write_u32(obj_va + 4, 0x000007C8)
        arena.write_u32(obj_va + 8, cstr_va)
        arena.write_u32(obj_va + 12, len(text.encode("utf-8")))
        return obj_va

    # Pre-allocate external ObjC class / metaclass pairs so class isa -> metaclass
    objc_classes: dict[str, int] = {}
    objc_metaclasses: dict[str, int] = {}
    ext_class_names = set()
    for b in mc["binds"]:
        sym = b["symbol"]
        if sym.startswith("_OBJC_CLASS_$_"):
            ext_class_names.add(sym[len("_OBJC_CLASS_$_"):])
        elif sym.startswith("_OBJC_METACLASS_$_"):
            ext_class_names.add(sym[len("_OBJC_METACLASS_$_"):])

    for cname in sorted(ext_class_names):
        m_va = arena.alloc(32, 8)
        c_va = arena.alloc(32, 8)
        ro_va = arena.alloc(40, 4)
        nm_va = arena.write_cstr(cname)
        # ObjC2 class_t layout: isa(0), superclass(4), cache(8), vtable(12), data(16)
        arena.write_u32(c_va + 0, m_va)
        arena.write_u32(c_va + 16, ro_va)
        arena.write_u32(ro_va + 16, nm_va)  # class_ro_t.name at +16
        arena.write_u32(m_va + 16, ro_va)
        objc_classes[cname] = c_va
        objc_metaclasses[cname] = m_va

    sym_addrs: dict[str, int] = {}
    func_sentinels: list[dict] = []
    next_sentinel = IMP_SENTINEL_BASE + 1

    # Allocate guest backing for every unique bound symbol
    unique_bind_syms = sorted({b["symbol"] for b in mc["binds"]})
    for sym in unique_bind_syms:
        if sym in BIND_FUNC_SYMS:
            va = next_sentinel
            next_sentinel += 1
            sym_addrs[sym] = va
            func_sentinels.append({"va": va, "symbol": sym})
        elif sym == "___CFConstantStringClassReference":
            sym_addrs[sym] = cfstr_isa_va
        elif sym == "__objc_empty_cache":
            sym_addrs[sym] = empty_cache_va
        elif sym == "__objc_empty_vtable":
            sym_addrs[sym] = empty_vtable_va
        elif sym.startswith("_OBJC_CLASS_$_"):
            sym_addrs[sym] = objc_classes[sym[len("_OBJC_CLASS_$_"):]]
        elif sym.startswith("_OBJC_METACLASS_$_"):
            sym_addrs[sym] = objc_metaclasses[sym[len("_OBJC_METACLASS_$_"):]]
        elif sym == "__DefaultRuneLocale":
            va = arena.alloc(4096, 16)
            init_darwin_runelocale(guest, va)
            sym_addrs[sym] = va
        elif sym == "___stderrp":
            file_struct = arena.alloc(128, 8)
            arena.write_u32(file_struct + 0, 2)  # sentinel marker for stderr
            ptr_va = arena.alloc(4, 4)
            arena.write_u32(ptr_va, file_struct)
            sym_addrs[sym] = ptr_va
        elif sym == "__ZNSs4_Rep20_S_empty_rep_storageE":
            va = arena.alloc(32, 8)  # 0 length, 0 cap, 0 refcount, 0 NUL
            sym_addrs[sym] = va
        elif sym in ("__ZTVN10__cxxabiv120__si_class_type_infoE", "__ZTVN10__cxxabiv117__class_type_infoE", "__ZTVSt9bad_alloc", "_OBJC_EHTYPE_$_NSException", "_OBJC_EHTYPE_id"):
            va = arena.alloc(64, 8)
            sym_addrs[sym] = va
        elif sym.startswith("__ZTV") or sym.startswith("__ZTT"):
            # libstdc++ vtable/VTT objects referenced by guest data: reserve a synthetic table.
            va = arena.alloc(512, 16)
            sym_addrs[sym] = va
        elif sym == "_CGAffineTransformIdentity":
            va = arena.alloc(24, 4)
            struct.pack_into("<6f", guest, va, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            sym_addrs[sym] = va
        elif sym in ("_CGRectZero", "_UIEdgeInsetsZero", "__ZSt7nothrow", "_kCFAllocatorDefault", "_UIBackgroundTaskInvalid", "_kCFTypeArrayCallBacks", "__NSConcreteGlobalBlock"):
            va = arena.alloc(64, 8)
            sym_addrs[sym] = va
        else:
            # Framework string constants (kEAGL*, kCA*, NS*, MP*, kAB*, kCF*, UI*):
            # extern NSString* const Sym -> GOT holds &Sym, so guest ldr reads *ptr -> CFString!
            label = sym[1:] if sym.startswith("_") else sym
            cf_va = make_cfstring(label)
            ptr_va = arena.alloc(4, 4)
            arena.write_u32(ptr_va, cf_va)
            sym_addrs[sym] = ptr_va

    # Populate minimal GNU libstdc++.6 vtable/VTT structures used by guest-inlined
    # stream construction/destruction/str() code.  The inlined basic_ostringstream
    # ctor loads VTT[1]/VTT[2], reads the virtual-base offset from VTT[1]-0xc and
    # installs vptrs at __ZTVSt19basic_ostringstream+0xc (basic_ostream) and +0x20
    # (basic_ios virtual base).  Layout follows GCC 4.2 Itanium ABI: a single
    # vbase offset precedes offset-to-top/typeinfo, so the primary address point
    # is at +0x0c and the secondary (basic_ios) address point at +0x20.
    ztv_oss_name = "__ZTVSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE"
    ztt_oss_name = "__ZTTSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE"
    if ztv_oss_name in sym_addrs and ztt_oss_name in sym_addrs:
        ztv_oss = sym_addrs[ztv_oss_name]
        ztt_oss = sym_addrs[ztt_oss_name]
        arena.write_u32(ztv_oss + 0x00, 0x2c)        # vbase offset (basic_ios @ +0x2c)
        arena.write_u32(ztv_oss + 0x04, 0)           # offset-to-top (primary)
        arena.write_u32(ztv_oss + 0x08, 0)           # typeinfo
        # primary vfunc slots: +0x0c, +0x10, +0x14 kept 0 (not invoked by guest inline code)
        arena.write_u32(ztv_oss + 0x18, (-0x2c) & 0xFFFFFFFF)  # offset-to-top (secondary)
        arena.write_u32(ztv_oss + 0x1c, 0)           # typeinfo (secondary)
        # secondary basic_ios address point is +0x20
        arena.write_u32(ztt_oss + 0x00, ztv_oss + 0x0c)  # complete/primary vptr
        arena.write_u32(ztt_oss + 0x04, ztv_oss + 0x0c)  # VTT[1]: basic_ostream base vptr
        arena.write_u32(ztt_oss + 0x08, ztv_oss + 0x20)  # VTT[2]: basic_ios virtual base vptr
    for ztv_name in (
        "__ZTVSt15basic_streambufIcSt11char_traitsIcEE",
        "__ZTVSt15basic_stringbufIcSt11char_traitsIcESaIcEE",
        "__ZTVSt9basic_iosIcSt11char_traitsIcEE",
    ):
        if ztv_name in sym_addrs:
            va = sym_addrs[ztv_name]
            arena.write_u32(va + 0x00, 0)  # offset-to-top
            arena.write_u32(va + 0x04, 0)  # typeinfo

    # Patch all 5,475 regular bind locations
    for b in mc["binds"]:
        va = b["va"]
        val = sym_addrs[b["symbol"]] + b["addend"]
        arena.write_u32(va, val)

    # Patch all __la_symbol_ptr lazy slots to their __symbol_stub4 address so indirect calls work too
    for s in mc["stubs"]:
        if s["kind"] == "lazy":
            arena.write_u32(s["ptr_va"], s["stub_va"])

    os.makedirs(os.path.dirname(OUT_BIN), exist_ok=True)
    with open(OUT_BIN, "wb") as f:
        f.write(guest)

    os.makedirs(os.path.dirname(OUT_MANIFEST), exist_ok=True)
    manifest = {
        "guest_size": len(guest),
        "syn_used": arena.cur - SYN_BASE,
        "cfstr_isa_va": cfstr_isa_va,
        "sym_addrs": sym_addrs,
        "func_sentinels": func_sentinels,
        "objc_classes": objc_classes,
        "objc_metaclasses": objc_metaclasses,
        "mod_init_func": mc["mod_init_func"],
    }
    with open(OUT_MANIFEST, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)

    with open(OUT_IMP_HEADER, "w", encoding="utf-8") as hf:
        hf.write("#ifndef GUEST_IMPORTS_H\n#define GUEST_IMPORTS_H\n#include <stdint.h>\n\n")
        hf.write(f"#define GUEST_CFSTR_ISA_VA 0x{cfstr_isa_va:08x}u\n")
        hf.write(f"#define GUEST_EMPTY_STR_REP_VA 0x{sym_addrs['__ZNSs4_Rep20_S_empty_rep_storageE']:08x}u\n")
        hf.write(f"#define GUEST_STDERR_PTR_VA 0x{sym_addrs['___stderrp']:08x}u\n")
        hf.write(f"#define GUEST_RUNELOCALE_VA 0x{sym_addrs['__DefaultRuneLocale']:08x}u\n\n")
        hf.write("static const uint32_t g_mod_init_addrs[] = {\n")
        for a in mc["mod_init_func"]:
            hf.write(f"    0x{a & ~1:08x}u,\n")
        hf.write("};\n")
        hf.write(f"#define GUEST_MOD_INIT_COUNT {len(mc['mod_init_func'])}u\n\n")
        hf.write("typedef struct { uint32_t va; const char *name; } GuestSentinel;\n")
        hf.write("static const GuestSentinel g_func_sentinels[] = {\n")
        for fs in func_sentinels:
            hf.write(f'    {{ 0x{fs["va"]:08x}u, "{fs["symbol"]}" }},\n')
        hf.write("};\n")
        hf.write(f"#define GUEST_SENTINEL_COUNT {len(func_sentinels)}u\n")
        hf.write("#endif\n")

    print(f"Wrote {OUT_BIN} ({len(guest):,} B), synthetic used={arena.cur - SYN_BASE:,} B, sentinels={len(func_sentinels)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
