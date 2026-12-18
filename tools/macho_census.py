"""Byte-level Mach-O & IPA resource census for Asphalt6HD-iOS (armv7 slice)."""
from __future__ import annotations

import hashlib
import io
import json
import os
import plistlib
import struct
import zipfile
from collections import Counter, defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP_DIR = os.path.join(ROOT, "analysis", "ipa_extract", "Payload", "Asphalt6.app")
IPA_PATH = os.path.join(ROOT, "Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa")
ORIG_FAT_PATH = os.path.join(APP_DIR, "Asphalt6")
# Derived, read-only armv7 slice extracted from the fat binary (original IPA untouched).
MACHO_PATH = os.path.join(ROOT, "analysis", "work", "asphalt6_armv7.macho")
REPORT_MD = os.path.join(ROOT, "analysis", "reports", "macho-census.md")
REPORT_JSON = os.path.join(ROOT, "analysis", "reports", "macho-census.json")

BIND_OPCODE_MASK = 0xF0
BIND_IMMEDIATE_MASK = 0x0F


def uleb128(buf: bytes, pos: int) -> tuple[int, int]:
    val, shift = 0, 0
    while True:
        b = buf[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            return val, pos
        shift += 7


def sleb128(buf: bytes, pos: int) -> tuple[int, int]:
    val, shift = 0, 0
    while True:
        b = buf[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        shift += 7
        if (b & 0x80) == 0:
            if b & 0x40:
                val -= 1 << shift
            return val, pos


def read_cstr(buf: bytes, pos: int) -> tuple[str, int]:
    end = buf.index(0, pos)
    return buf[pos:end].decode("utf-8", errors="replace"), end + 1


def parse_bind_opcodes(buf: bytes, segs: list[dict], is_lazy: bool = False) -> list[dict]:
    records = []
    pos = 0
    end = len(buf)
    seg_idx = 0
    seg_off = 0
    sym_name = ""
    sym_flags = 0
    btype = 1  # POINTER
    addend = 0
    lib_ord = 0

    def emit_one(sidx: int, soff: int) -> None:
        seg = segs[sidx]
        records.append({
            "va": seg["vmaddr"] + soff,
            "seg": seg["name"],
            "seg_off": soff,
            "lib_ord": lib_ord,
            "symbol": sym_name,
            "type": btype,
            "flags": sym_flags,
            "addend": addend,
        })

    while pos < end:
        op = buf[pos]
        opcode = op & BIND_OPCODE_MASK
        imm = op & BIND_IMMEDIATE_MASK
        pos += 1
        if opcode == 0x00:  # DONE
            if is_lazy:
                continue
            break
        elif opcode == 0x10:  # SET_DYLIB_ORDINAL_IMM
            lib_ord = imm
        elif opcode == 0x20:  # SET_DYLIB_ORDINAL_ULEB
            lib_ord, pos = uleb128(buf, pos)
        elif opcode == 0x30:  # SET_DYLIB_SPECIAL_IMM
            lib_ord = -(16 - imm) if imm else 0
        elif opcode == 0x40:  # SET_SYMBOL_TRAILING_FLAGS_IMM
            sym_flags = imm
            sym_name, pos = read_cstr(buf, pos)
        elif opcode == 0x50:  # SET_TYPE_IMM
            btype = imm
        elif opcode == 0x60:  # SET_ADDEND_SLEB
            addend, pos = sleb128(buf, pos)
        elif opcode == 0x70:  # SET_SEGMENT_AND_OFFSET_ULEB
            seg_idx = imm
            seg_off, pos = uleb128(buf, pos)
        elif opcode == 0x80:  # ADD_ADDR_ULEB
            delta, pos = uleb128(buf, pos)
            seg_off = (seg_off + delta) & 0xFFFFFFFF
        elif opcode == 0x90:  # DO_BIND
            emit_one(seg_idx, seg_off)
            seg_off = (seg_off + 4) & 0xFFFFFFFF
        elif opcode == 0xA0:  # DO_BIND_ADD_ADDR_ULEB
            emit_one(seg_idx, seg_off)
            delta, pos = uleb128(buf, pos)
            seg_off = (seg_off + 4 + delta) & 0xFFFFFFFF
        elif opcode == 0xB0:  # DO_BIND_ADD_ADDR_IMM_SCALED
            emit_one(seg_idx, seg_off)
            seg_off = (seg_off + 4 + imm * 4) & 0xFFFFFFFF
        elif opcode == 0xC0:  # DO_BIND_ULEB_TIMES_SKIPPING_ULEB
            count, pos = uleb128(buf, pos)
            skip, pos = uleb128(buf, pos)
            for _ in range(count):
                emit_one(seg_idx, seg_off)
                seg_off = (seg_off + 4 + skip) & 0xFFFFFFFF
        else:
            raise ValueError(f"Unknown bind opcode 0x{op:02x} at {pos - 1}")
    return records


def parse_export_trie(buf: bytes, text_vmaddr: int) -> list[dict]:
    exports = []
    if not buf:
        return exports
    stack = [(0, "")]
    visited = set()
    while stack:
        off, prefix = stack.pop()
        if (off, prefix) in visited:
            continue
        visited.add((off, prefix))
        tsize, pos = uleb128(buf, off)
        if tsize:
            flags, p2 = uleb128(buf, pos)
            kind = flags & 0x03
            if (flags & 0x08):  # REEXPORT
                ord_, p2 = uleb128(buf, p2)
                imp, _ = read_cstr(buf, p2)
                exports.append({"name": prefix, "flags": flags, "kind": "reexport", "ord": ord_, "import": imp, "va": None})
            elif (flags & 0x10):  # STUB_AND_RESOLVER
                stub_off, p2 = uleb128(buf, p2)
                res_off, _ = uleb128(buf, p2)
                exports.append({"name": prefix, "flags": flags, "kind": "stub_resolver", "va": text_vmaddr + stub_off, "resolver_va": text_vmaddr + res_off})
            else:
                sym_off, _ = uleb128(buf, p2)
                exports.append({"name": prefix, "flags": flags, "kind": kind, "va": text_vmaddr + sym_off})
        cpos = pos + tsize
        nchild = buf[cpos]
        cpos += 1
        children = []
        for _ in range(nchild):
            edge, cpos = read_cstr(buf, cpos)
            child_off, cpos = uleb128(buf, cpos)
            children.append((child_off, prefix + edge))
        for item in reversed(children):
            stack.append(item)
    return exports


def parse_function_starts(buf: bytes, text_vmaddr: int) -> list[int]:
    addrs = []
    pos = 0
    cur = text_vmaddr
    while pos < len(buf):
        delta, pos = uleb128(buf, pos)
        if delta == 0:
            break
        cur += delta
        addrs.append(cur)
    return addrs


def cdiv(a: int, b: int) -> int:
    return int(a / b)


def cmod(a: int, b: int) -> int:
    return a - cdiv(a, b) * b


def s8(v: int) -> int:
    v &= 0xFF
    return v - 256 if v >= 128 else v


def decode_file000000(path: str) -> tuple[list[tuple[str, str]], bytes]:
    raw = open(path, "rb").read()
    key = 0x4F
    w = [0, 0, 0]
    out = bytearray()
    for i, b in enumerate(raw):
        diff_u = (s8(b) - key) & 0xFF
        out.append(diff_u)
        diff_s = s8(diff_u)
        w[i % 3] = diff_s
        t = cmod(cmod(diff_s, 2) * cdiv(diff_s, 2), 0x4F)
        s = w[0] + w[1] + w[2]
        key = cmod((i % 3 - 1) * t + key + cdiv(s, 3), 256)
        if key < 0:
            key += 256
    text = bytes(out).decode("latin1")
    lines = [ln for ln in text.splitlines() if ln]
    pairs = []
    for ln in lines[:-1]:
        if ":" in ln:
            k, v = ln.split(":", 1)
            pairs.append((k, v))
        elif "\t" in ln:
            k, v = ln.split("\t", 1)
            pairs.append((k, v))
        else:
            pairs.append((ln, ""))
    return pairs, bytes(out)


def unscramble_head4(buf: bytes) -> bytes:
    if len(buf) < 4:
        return buf
    hdr = bytes((buf[i] - (i + 1)) & 0xFF for i in range(4))
    return hdr + buf[4:]


def main() -> int:
    data = open(MACHO_PATH, "rb").read()
    magic, cputype, cpusub, filetype, ncmds, sizeofcmds, mflags = struct.unpack_from("<7I", data, 0)
    assert magic == 0xFEEDFACE

    segs = []
    sections = []
    sec_by_name = {}
    dylibs = []
    dyld_info = None
    symtab_info = None
    dysymtab_info = None
    func_starts_info = None
    enc_info = None
    entry_pc = None

    off = 28
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<2I", data, off)
        if cmd == 1:  # LC_SEGMENT
            segname, vmaddr, vmsize, fileoff, filesize, maxp, initp, nsects, sflags = struct.unpack_from("<16s8I", data, off + 8)
            segname = segname.split(b"\x00", 1)[0].decode()
            segs.append({"name": segname, "vmaddr": vmaddr, "vmsize": vmsize, "fileoff": fileoff, "filesize": filesize})
            soff = off + 56
            for _ in range(nsects):
                sname, seg, addr, size, foff, align, reloff, nreloc, stype, r1, r2 = struct.unpack_from("<16s16s9I", data, soff)
                sname = sname.split(b"\x00", 1)[0].decode()
                seg = seg.split(b"\x00", 1)[0].decode()
                rec = {"seg": seg, "name": sname, "addr": addr, "size": size, "foff": foff, "flags": stype, "r1": r1, "r2": r2}
                sections.append(rec)
                sec_by_name[f"{seg}.{sname}"] = rec
                soff += 68
        elif cmd in (0x0C, 0x80000018, 0x8000001F, 0x80000023):  # LOAD_DYLIB / LOAD_WEAK_DYLIB / REEXPORT / UPWARD
            name_off = struct.unpack_from("<I", data, off + 8)[0]
            dylib_path = data[off + name_off : off + cmdsize].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
            dylibs.append((dylib_path, cmd == 0x80000018))
        elif cmd in (0x22, 0x80000022):  # LC_DYLD_INFO(_ONLY)
            dyld_info = struct.unpack_from("<10I", data, off + 8)
        elif cmd == 0x02:  # LC_SYMTAB
            symtab_info = struct.unpack_from("<4I", data, off + 8)
        elif cmd == 0x0B:  # LC_DYSYMTAB
            dysymtab_info = struct.unpack_from("<18I", data, off + 8)
        elif cmd == 0x21:  # LC_ENCRYPTION_INFO
            enc_info = struct.unpack_from("<3I", data, off + 8)
        elif cmd == 0x26:  # LC_FUNCTION_STARTS
            func_starts_info = struct.unpack_from("<2I", data, off + 8)
        elif cmd == 0x05:  # LC_UNIXTHREAD
            # ARM thread state: flavor(1), count(17), r0..r12, sp, lr, pc, cpsr
            regs = struct.unpack_from("<17I", data, off + 16)
            entry_pc = regs[15]
        off += cmdsize

    def lib_name(ord_: int) -> str:
        if 1 <= ord_ <= len(dylibs):
            return dylibs[ord_ - 1][0]
        return f"<special:{ord_}>"

    def va_to_foff(va: int) -> int | None:
        for s in segs:
            if s["filesize"] and s["vmaddr"] <= va < s["vmaddr"] + s["filesize"]:
                return s["fileoff"] + (va - s["vmaddr"])
        return None

    def va_cstr(va: int) -> str:
        fo = va_to_foff(va)
        if fo is None:
            return f"<unmapped:0x{va:08x}>"
        end = data.find(b"\x00", fo)
        return data[fo:end].decode("utf-8", errors="replace")

    def va_u32(va: int) -> int | None:
        fo = va_to_foff(va)
        if fo is None or fo + 4 > len(data):
            return None
        return struct.unpack_from("<I", data, fo)[0]

    rebase_off, rebase_sz, bind_off, bind_sz, weak_off, weak_sz, lazy_off, lazy_sz, exp_off, exp_sz = dyld_info
    binds = parse_bind_opcodes(data[bind_off : bind_off + bind_sz], segs, is_lazy=False)
    weak_binds = parse_bind_opcodes(data[weak_off : weak_off + weak_sz], segs, is_lazy=False)
    lazy_binds = parse_bind_opcodes(data[lazy_off : lazy_off + lazy_sz], segs, is_lazy=True)
    for rec in binds + lazy_binds:
        rec["dylib"] = lib_name(rec["lib_ord"])
    for rec in weak_binds:
        rec["dylib"] = "<weak>"

    text_seg = next(s for s in segs if s["name"] == "__TEXT")
    exports = parse_export_trie(data[exp_off : exp_off + exp_sz], text_seg["vmaddr"])

    text_sec = sec_by_name["__TEXT.__text"]
    text_end = text_sec["addr"] + text_sec["size"]
    text_exports = [e for e in exports if e["va"] is not None and text_sec["addr"] <= e["va"] < text_end]
    arm_exports = [e for e in text_exports if (e["va"] & 1) == 0]
    thumb_exports = [e for e in text_exports if (e["va"] & 1) == 1]

    fstarts = parse_function_starts(data[func_starts_info[0] : func_starts_info[0] + func_starts_info[1]], text_seg["vmaddr"]) if func_starts_info else []

    # Map lazy + bind + internal weak pointers to stubs
    lazy_by_va = {r["va"]: r for r in lazy_binds}
    bind_by_va = {r["va"]: r for r in binds}
    weak_by_va = {r["va"]: r for r in weak_binds}
    stub_sec = sec_by_name["__TEXT.__symbol_stub4"]
    stubs = []
    unresolved_stubs = 0
    stub_kinds = Counter()
    for i in range(stub_sec["size"] // 12):
        va = stub_sec["addr"] + i * 12
        w0, w1, ptr_va = struct.unpack_from("<3I", data, stub_sec["foff"] + i * 12)
        assert w0 == 0xE59FC000 and w1 == 0xE59CF000, f"Unexpected stub encoding at 0x{va:08x}"
        val = va_u32(ptr_va)
        if ptr_va in lazy_by_va:
            t = lazy_by_va[ptr_va]
            kind, sym, dl, target_va = "lazy", t["symbol"], t["dylib"], None
        elif ptr_va in bind_by_va:
            t = bind_by_va[ptr_va]
            kind, sym, dl, target_va = "bind", t["symbol"], t["dylib"], None
        elif ptr_va in weak_by_va and val and text_sec["addr"] <= (val & ~1) < text_end:
            t = weak_by_va[ptr_va]
            kind, sym, dl, target_va = "weak_internal", t["symbol"], "<self>", val
        else:
            kind, sym, dl, target_va = "unresolved", None, None, val
            unresolved_stubs += 1
        stub_kinds[kind] += 1
        stubs.append({
            "stub_va": va,
            "ptr_va": ptr_va,
            "kind": kind,
            "symbol": sym,
            "dylib": dl,
            "target_va": target_va,
        })

    bind_types = Counter(r["type"] for r in binds)
    bind_addends = Counter(r["addend"] for r in binds)

    # __mod_init_func
    mi_sec = sec_by_name["__DATA.__mod_init_func"]
    mod_inits = list(struct.unpack_from(f"<{mi_sec['size'] // 4}I", data, mi_sec["foff"]))
    exp_by_va = {}
    for e in exports:
        if e["va"] is not None:
            exp_by_va.setdefault(e["va"] & ~1, []).append(e["name"])

    # __program_vars
    pv_sec = sec_by_name["__DATA.__program_vars"]
    pvars = list(struct.unpack_from("<5I", data, pv_sec["foff"]))

    # ObjC2 metadata
    sel_sec = sec_by_name["__DATA.__objc_selrefs"]
    selrefs = []
    for i in range(sel_sec["size"] // 4):
        va = sel_sec["addr"] + i * 4
        ptr = va_u32(va)
        selrefs.append({"va": va, "str_va": ptr, "name": va_cstr(ptr)})

    cref_sec = sec_by_name["__DATA.__objc_classrefs"]
    classrefs = []
    for i in range(cref_sec["size"] // 4):
        va = cref_sec["addr"] + i * 4
        b = bind_by_va.get(va)
        ptr = va_u32(va)
        classrefs.append({"va": va, "bind": b["symbol"] if b else None, "ptr": ptr})

    sref_sec = sec_by_name["__DATA.__objc_superrefs"]
    superrefs = []
    for i in range(sref_sec["size"] // 4):
        va = sref_sec["addr"] + i * 4
        b = bind_by_va.get(va)
        ptr = va_u32(va)
        superrefs.append({"va": va, "bind": b["symbol"] if b else None, "ptr": ptr})

    clist_sec = sec_by_name["__DATA.__objc_classlist"]
    objc_classes = []
    for i in range(clist_sec["size"] // 4):
        cls_va = va_u32(clist_sec["addr"] + i * 4)
        isa, supercls, cache, vtable, data_ptr = [va_u32(cls_va + k * 4) for k in range(5)]
        ro_flags, inst_start, inst_size, ivar_layout, name_va, bm_list, bp_list, ivars_va, weak_ivars, props_va = [va_u32(data_ptr + k * 4) for k in range(10)]
        cls_name = va_cstr(name_va)
        methods = []
        if bm_list:
            entsize, count = va_u32(bm_list) & ~3, va_u32(bm_list + 4)
            for m in range(count):
                base = bm_list + 8 + m * entsize
                mname = va_cstr(va_u32(base))
                mtypes = va_cstr(va_u32(base + 4))
                imp = va_u32(base + 8)
                methods.append({"name": mname, "types": mtypes, "imp": imp})
        class_methods = []
        if isa:
            mc_data_ptr = va_u32(isa + 16)
            mc_bm = va_u32(mc_data_ptr + 20) if mc_data_ptr else 0
            if mc_bm:
                entsize, count = va_u32(mc_bm) & ~3, va_u32(mc_bm + 4)
                for m in range(count):
                    base = mc_bm + 8 + m * entsize
                    class_methods.append({"name": va_cstr(va_u32(base)), "types": va_cstr(va_u32(base + 4)), "imp": va_u32(base + 8)})
        objc_classes.append({
            "cls_va": cls_va,
            "name": cls_name,
            "super_va": supercls,
            "super_bind": bind_by_va[cls_va + 4]["symbol"] if (cls_va + 4) in bind_by_va else None,
            "inst_size": inst_size,
            "method_count": len(methods),
            "methods": methods,
            "class_methods": class_methods,
        })

    cfs_sec = sec_by_name["__DATA.__cfstring"]
    cfstrings = []
    for i in range(cfs_sec["size"] // 16):
        va = cfs_sec["addr"] + i * 16
        isa, flags, cstr_va, length = struct.unpack_from("<4I", data, cfs_sec["foff"] + i * 16)
        cfstrings.append({"va": va, "flags": flags, "cstr_va": cstr_va, "length": length, "text": va_cstr(cstr_va) if flags == 0x7C8 else "<utf16>"})

    # IPA Resources & Obfuscation Audit (Asphalt 6: Payload/Asphalt6.app/data/file*.dat)
    res_dir = os.path.join(APP_DIR, "data")
    map_pairs, map_raw = decode_file000000(os.path.join(res_dir, "file000000.dat"))
    dat_headers = Counter()
    zip_stats = {"zip_count": 0, "total_entries": 0, "pvrtc4_files": [], "shaders": [], "exts": Counter(), "texture_names": []}
    name_exts = Counter()
    for dat_name, vpath in map_pairs:
        name_exts[os.path.splitext(vpath.lower())[1] or "<noext>"] += 1
        fp = os.path.join(res_dir, dat_name)
        if not os.path.isfile(fp):
            dat_headers["MISSING"] += 1
            continue
        blob = open(fp, "rb").read()
        raw4 = blob[:4]
        un4 = unscramble_head4(blob[:4])
        if un4 == b"PK\x03\x04":
            dat_headers["ZIP(obf PK)"] += 1
            full = unscramble_head4(blob)
            zf = zipfile.ZipFile(io.BytesIO(full))
            zip_stats["zip_count"] += 1
            for zi in zf.infolist():
                if zi.is_dir():
                    continue
                zip_stats["total_entries"] += 1
                low = zi.filename.lower()
                ext = os.path.splitext(low)[1] or "<noext>"
                zip_stats["exts"][ext] += 1
                if ".pvrtc" in low:
                    zip_stats["pvrtc4_files"].append((vpath, zi.filename, zi.file_size))
                if any(tok in low for tok in (".vsh", ".fsh", ".glsl", ".cg", ".hlsl", "shader")):
                    zip_stats["shaders"].append((vpath, zi.filename, zi.file_size))
        elif vpath.lower().endswith(".tga") and un4[2:3] == b"\x02":
            dat_headers["TGA(obf hdr, raw pixels)"] += 1
            tw, th = struct.unpack_from("<HH", blob, 12)
            zip_stats["texture_names"].append((vpath, tw, th))
        elif un4[:2] == b"<?":
            dat_headers["XML(obf)"] += 1
        elif un4[:2] in (b"FW", b"CW", b"ZW"):
            dat_headers["SWF(obf FWS)"] += 1
        elif vpath.lower().endswith((".glsl", ".cg", ".hlsl", ".txt", ".bar", ".ttf", ".otf")):
            dat_headers["SHADER/TEXT(obf first4)"] += 1
        elif vpath.lower().endswith((".m4v",)):
            dat_headers["VIDEO(obf first4)"] += 1
        else:
            dat_headers[f"OTHER({os.path.splitext(vpath.lower())[1] or 'noext'})"] += 1



    # Dylib stats
    bind_libs = Counter(r["dylib"] for r in binds)
    lazy_libs = Counter(r["dylib"] for r in lazy_binds)
    weak_syms = Counter(r["symbol"] for r in weak_binds)

    # Save JSON
    os.makedirs(os.path.dirname(REPORT_JSON), exist_ok=True)
    ipa_sha = hashlib.sha256(open(IPA_PATH, "rb").read()).hexdigest()
    fat_sha = hashlib.sha256(open(ORIG_FAT_PATH, "rb").read()).hexdigest()
    slice_sha = hashlib.sha256(open(MACHO_PATH, "rb").read()).hexdigest()
    summary_json = {
        "entry_pc": entry_pc,
        "ipa": {"path": os.path.basename(IPA_PATH), "size": os.path.getsize(IPA_PATH), "sha256": ipa_sha},
        "fat_binary": {"size": os.path.getsize(ORIG_FAT_PATH), "sha256": fat_sha, "slice": "armv7", "slice_size": os.path.getsize(MACHO_PATH), "slice_sha256": slice_sha},
        "dylibs": dylibs,
        "program_vars": pvars,
        "segs": segs,
        "sections": sections,
        "counts": {
            "binds": len(binds),
            "weak_binds": len(weak_binds),
            "lazy_binds": len(lazy_binds),
            "exports_total": len(exports),
            "exports_text": len(text_exports),
            "exports_arm": len(arm_exports),
            "exports_thumb": len(thumb_exports),
            "function_starts": len(fstarts),
            "stubs": len(stubs),
            "unresolved_stubs": unresolved_stubs,
            "mod_init_func": len(mod_inits),
            "objc_classes": len(objc_classes),
            "objc_selrefs": len(selrefs),
            "objc_classrefs": len(classrefs),
            "objc_superrefs": len(superrefs),
            "cfstrings": len(cfstrings),
            "file000000_mappings": len(map_pairs),
        },
        "mod_init_func": mod_inits,
        "stubs": stubs,
        "binds": binds,
        "weak_binds": weak_binds,
        "lazy_binds": lazy_binds,
        "function_starts": fstarts,
        "text_exports": text_exports,
        "objc_classes": objc_classes,
        "selrefs": selrefs,
        "classrefs": classrefs,
        "superrefs": superrefs,
        "cfstrings": cfstrings,
    }
    with open(REPORT_JSON, "w", encoding="utf-8") as f:
        json.dump(summary_json, f, indent=2)

    # Write Markdown report
    lines = [
        "# Mach-O & IPA Byte-Level Census (`Payload/Asphalt6.app/Asphalt6`, armv7 slice)",
        "",
        "## 1. Binary Summary",
        f"- **IPA:** `{os.path.basename(IPA_PATH)}` `{os.path.getsize(IPA_PATH):,}` B, SHA-256 `{ipa_sha}`",
        f"- **Fat Binary (`Payload/Asphalt6.app/Asphalt6`):** `{os.path.getsize(ORIG_FAT_PATH):,}` B, SHA-256 `{fat_sha}`, slices `armv6` (`cpusub 6`) + `armv7` (`cpusub 9`, analyzed here: `{os.path.getsize(MACHO_PATH):,}` B, SHA-256 `{slice_sha}`)",
        f"- **Entry PC (`LC_UNIXTHREAD`):** `0x{entry_pc:08x}`",
        f"- **`LC_ENCRYPTION_INFO`:** `cryptoff={enc_info[0]} cryptsize={enc_info[1]} cryptid={enc_info[2]}`",
        f"- **`LC_SYMTAB`:** `nsyms={symtab_info[1]}`",
        f"- **`__program_vars`:** `{[hex(x) for x in pvars]}`",
        f"- **`LC_DYLD_INFO_ONLY`:** rebase=`{rebase_sz}` B (`0`), bind=`{len(binds)}`, weak_bind=`{len(weak_binds)}`, lazy_bind=`{len(lazy_binds)}`, exports=`{len(exports)}`",
        f"- **Text Exports:** `{len(text_exports)}` (`{len(arm_exports)}` ARM, `{len(thumb_exports)}` Thumb-2 bit-0 set)",
        f"- **`LC_FUNCTION_STARTS`:** {'present (' + str(len(fstarts)) + ')' if func_starts_info else 'not present in binary'}",
        f"- **`__symbol_stub4`:** `{len(stubs)}` × 12-byte ARM stubs (`{dict(stub_kinds)}`, `{unresolved_stubs}` unresolved)",
        f"- **Bind types / non-zero addends:** types={dict(bind_types)}, top addends={bind_addends.most_common(6)}",
        f"- **`__mod_init_func`:** `{len(mod_inits)}` C++ static constructors",
        f"- **ObjC2:** `{len(objc_classes)}` classes, `{len(selrefs)}` selrefs, `{len(classrefs)}` classrefs, `{len(superrefs)}` superrefs, `{len(cfstrings)}` CFStrings",
        "",
        "## 2. Dynamic Libraries & Import Distribution",
        "| Ordinal | Kind | Dylib | Bind | Lazy |",
        "|---:|---|---|---:|---:|",
    ]
    for idx, (dl, is_weak) in enumerate(dylibs, 1):
        kind = "weak" if is_weak else "strong"
        lines.append(f"| {idx} | {kind} | `{dl}` | {bind_libs[dl]} | {lazy_libs[dl]} |")
    lines += [
        "",
        f"Weak bind slots total: `{len(weak_binds)}` across `{len(weak_syms)}` unique symbols.",
        "",
        f"## 3. ObjC2 Classes ({len(objc_classes)})",
        "| Class | Super / Bind | Instance Size | Methods |",
        "|---|---|---:|---:|",
    ]
    for c in objc_classes:
        sup = c["super_bind"] or (f"0x{c['super_va']:08x}" if c["super_va"] else "-")
        lines.append(f"| `{c['name']}` | `{sup}` | {c['inst_size']} | {c['method_count']} |")

    lines += [
        "",
        "## 4. External ObjC ClassRefs & SuperRefs",
        "Unique external classes bound into `__objc_classrefs` / `__objc_superrefs`:",
    ]
    ext_cls = sorted({r["bind"] for r in classrefs + superrefs if r["bind"]})
    for name in ext_cls:
        lines.append(f"- `{name}`")

    lines += [
        "",
        "## 5. VFS & Archive Asset Census (`data/file000000.dat` -> `data/file*.dat`)",
        f"- `file000000.dat` verified trailer: `{map_raw[-6:]!r}`; `{len(map_pairs)}` mapped files.",
        f"- Mapped virtual name extensions: `{dict(name_exts.most_common())}`",
        "- `file*.dat` post-4B-unscramble breakdown:",
    ]
    for k, v in dat_headers.most_common():
        lines.append(f"  - `{k}`: {v}")
    lines += [
        f"- ZIP archives inspected: `{zip_stats['zip_count']}` archives, `{zip_stats['total_entries']}` files",
        "- Inner ZIP extensions (top 20):",
    ]
    for k, v in zip_stats["exts"].most_common(20):
        lines.append(f"  - `{k}`: {v}")
    lines.append(f"- Inner PVRTC textures (`.pvrtc` in filename): `{len(zip_stats['pvrtc4_files'])}`")
    for vp, fn, sz in zip_stats["pvrtc4_files"][:15]:
        lines.append(f"  - `{vp}` :: `{fn}` ({sz} B)")
    lines.append(f"- Inner shader candidates: `{len(zip_stats['shaders'])}`")
    for vp, fn, sz in zip_stats["shaders"][:20]:
        lines.append(f"  - `{vp}` :: `{fn}` ({sz} B)")

    with open(REPORT_MD, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")

    print(f"Wrote {REPORT_MD} and {REPORT_JSON}")
    print(f"Summary: stubs={len(stubs)} (unresolved={unresolved_stubs}), mod_inits={len(mod_inits)}, fstarts={len(fstarts)}, text_exports={len(text_exports)} (arm={len(arm_exports)}, thumb={len(thumb_exports)}), pvrtc={len(zip_stats['pvrtc4_files'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
