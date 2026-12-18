#!/usr/bin/env python3
"""Compile runtime/*.c and link all lifted chunk/table objects into build/asphalt6.exe."""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import time
import zlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNTIME_DIR = ROOT / "runtime"
BUILD_DIR = ROOT / "build"
OBJ_DIR = BUILD_DIR / "obj"
GCC_EXE = Path(
    r"C:\Users\Baz\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin\gcc.exe"
)
ANGLE_SRC_DIR = Path(os.environ.get("ASPHALT6_ANGLE_DIR") or str(BUILD_DIR))
ANGLE_DLLS = ("libEGL.dll", "libGLESv2.dll", "d3dcompiler_47.dll")

CFLAGS = [
    "-std=c11",
    "-O2",
    "-fno-ident",
    "-march=x86-64",
    "-mtune=generic",
    "-I" + str(ROOT),
    "-Wall",
    "-Wextra",
    "-Wno-unused-parameter",
    "-Wno-sign-compare",
]


def compile_runtime_unit(src: Path, force: bool) -> tuple[str, int, str]:
    obj = OBJ_DIR / f"rt_{src.stem}.o"
    if not force and obj.exists() and obj.stat().st_mtime >= src.stat().st_mtime:
        return src.name, 0, "cached"
    cmd = [str(GCC_EXE), *CFLAGS, "-c", str(src), "-o", str(obj)]
    p = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
    return src.name, p.returncode, (p.stdout + p.stderr).strip()


def _load_icon_image(path: Path):
    from PIL import Image

    data = path.read_bytes()
    if data.startswith(b"\x89PNG\r\n\x1a\n") and b"CgBI" in data[:64]:
        off = 8
        w = h = 0
        idat = bytearray()
        while off + 8 <= len(data):
            ln, typ = struct.unpack(">I4s", data[off : off + 8])
            payload = data[off + 8 : off + 8 + ln]
            off += 12 + ln
            if typ == b"IHDR":
                w, h = struct.unpack(">II", payload[:8])
            elif typ == b"IDAT":
                idat.extend(payload)
        raw = zlib.decompress(bytes(idat), -zlib.MAX_WBITS)
        stride = 1 + w * 4
        prev = bytearray(w * 4)
        rgba = bytearray(w * h * 4)
        for y in range(h):
            ftype = raw[y * stride]
            row = bytearray(raw[y * stride + 1 : (y + 1) * stride])
            for x in range(w * 4):
                a = row[x - 4] if x >= 4 else 0
                b = prev[x]
                c = prev[x - 4] if x >= 4 else 0
                if ftype == 1:
                    row[x] = (row[x] + a) & 0xFF
                elif ftype == 2:
                    row[x] = (row[x] + b) & 0xFF
                elif ftype == 3:
                    row[x] = (row[x] + ((a + b) >> 1)) & 0xFF
                elif ftype == 4:
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                    row[x] = (row[x] + pr) & 0xFF
            prev = row
            out_off = y * w * 4
            for px in range(w):
                b_ch, g_ch, r_ch, a_ch = row[px * 4 : px * 4 + 4]
                if 0 < a_ch < 255:
                    r_ch = min(255, (r_ch * 255 + (a_ch >> 1)) // a_ch)
                    g_ch = min(255, (g_ch * 255 + (a_ch >> 1)) // a_ch)
                    b_ch = min(255, (b_ch * 255 + (a_ch >> 1)) // a_ch)
                rgba[out_off + px * 4 : out_off + px * 4 + 4] = bytes((r_ch, g_ch, b_ch, a_ch))
        return Image.frombytes("RGBA", (w, h), bytes(rgba))

    im = Image.open(path)
    im.load()
    return im.convert("RGBA")


def _build_clean_icon_image():
    """Simple flat-color vector-style app icon (low entropy; AV-friendly)."""
    from PIL import Image, ImageDraw, ImageFont
    size = 256
    im = Image.new("RGB", (size, size), (10, 24, 48))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([8, 8, 247, 247], radius=40, fill=(10, 24, 48),
                        outline=(245, 166, 35), width=14)
    font = None
    for fp in (r"C:\Windows\Fonts\arialbd.ttf", r"C:\Windows\Fonts\segoeuib.ttf"):
        try:
            font = ImageFont.truetype(fp, 190)
            break
        except OSError:
            pass
    if font is None:
        font = ImageFont.load_default()
        d.text((92, 108), "6", font=font, fill=(245, 248, 255))
    else:
        d.text((76, 14), "6", font=font, fill=(245, 248, 255))
    return im


def _write_bmp_ico(im, ico_out: Path, sizes) -> None:
    """Write uncompressed BMP/DIB icon frames (no PNG/high-entropy data)."""
    import struct
    frames = []
    for w, h in sizes:
        q = im.resize((w, h), 3).convert("RGBA")  # 3 = LANCZOS
        px = q.load()
        xor = bytearray()
        for y in range(h - 1, -1, -1):
            for x in range(w):
                r, g, b, a = px[x, y]
                xor.extend((b, g, r, a))
        and_row = ((w + 31) // 32) * 4
        andmask = b"\0" * (and_row * h)
        hdr = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0,
                          len(xor) + len(andmask), 0, 0, 0, 0)
        frames.append((w, h, hdr + bytes(xor) + andmask))
    out = bytearray(struct.pack("<HHH", 0, 1, len(frames)))
    off = 6 + 16 * len(frames)
    data = bytearray()
    for w, h, blob in frames:
        out.extend(struct.pack("<BBBBHHII", w if w < 256 else 0, h if h < 256 else 0,
                               0, 0, 1, 32, len(blob), off))
        off += len(blob)
        data.extend(blob)
    ico_out.write_bytes(bytes(out + data))


def ensure_app_icon(force: bool) -> Path | None:
    ico_out = BUILD_DIR / "asphalt6_icon.ico"
    if not force and ico_out.exists():
        return ico_out
    ico_out.parent.mkdir(parents=True, exist_ok=True)
    im = _build_clean_icon_image()
    sizes = [(16, 16), (32, 32), (48, 48), (64, 64), (128, 128)]
    _write_bmp_ico(im, ico_out, sizes)
    print(f"Generated clean low-entropy app icon -> {ico_out} ({ico_out.stat().st_size} B)")
    return ico_out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--force", action="store_true", help="Recompile all runtime/*.c")
    ap.add_argument("--console", action="store_true", help="Link as console subsystem instead of -mwindows GUI")
    ap.add_argument("--release", action="store_true", help="Link stripped portable game executable to build/release/asphalt6.exe")
    ap.add_argument("--jobs", type=int, default=8)
    args = ap.parse_args()

    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    rt_srcs = sorted(RUNTIME_DIR.glob("*.c"))
    t0 = time.time()
    failed = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as ex:
        futs = [ex.submit(compile_runtime_unit, s, args.force) for s in rt_srcs]
        for fut in as_completed(futs):
            name, rc, msg = fut.result()
            if rc != 0:
                failed += 1
                print(f"FAIL {name}:\n{msg}")
            elif msg != "cached" and msg:
                print(f"WARN {name}:\n{msg}")
            else:
                print(f"OK {name} ({msg or 'compiled'})")

    if failed:
        print(f"Runtime compile failed: {failed} unit(s)")
        return 1

    chunk_objs = sorted(OBJ_DIR.glob("chunk_*.o"))
    table_obj = OBJ_DIR / "table.o"
    rt_objs = [OBJ_DIR / f"rt_{s.stem}.o" for s in rt_srcs]
    if not table_obj.exists() or len(chunk_objs) < 1:
        print(f"ERROR: missing chunk/table objects, found {len(chunk_objs)} chunks + table={table_obj.exists()}")
        return 1

    icon_file = ensure_app_icon(args.force)

    res_obj = None
    windres = GCC_EXE.parent / "windres.exe"
    rc_file = RUNTIME_DIR / "asphalt6.rc"
    manifest_file = RUNTIME_DIR / "asphalt6.manifest"
    if windres.exists() and rc_file.exists():
        res_out = OBJ_DIR / "asphalt6.res.o"
        rc_inputs = [p for p in (rc_file, manifest_file, icon_file) if p and p.exists()]
        newest_mtime = max(p.stat().st_mtime for p in rc_inputs)
        if args.force or not res_out.exists() or res_out.stat().st_mtime < newest_mtime:
            rp = subprocess.run(
                [str(windres), "-I", str(BUILD_DIR), str(rc_file), "-o", str(res_out)],
                cwd=str(ROOT),
                capture_output=True,
                text=True,
            )
            if rp.returncode != 0:
                print(f"FAIL windres:\n{rp.stdout}{rp.stderr}")
                return rp.returncode or 1
        res_obj = res_out

    rsp = BUILD_DIR / "link_objs.rsp"
    all_objs = [*rt_objs, *([res_obj] if res_obj else []), table_obj, *chunk_objs]
    rsp.write_text("\n".join(str(p).replace("\\", "/") for p in all_objs) + "\n", encoding="utf-8")

    out_exe = BUILD_DIR / "asphalt6.exe"
    if args.release:
        out_exe = BUILD_DIR / "release" / "asphalt6.exe"
        out_exe.parent.mkdir(parents=True, exist_ok=True)
    link_cmd = [
        str(GCC_EXE),
        f"@{rsp}",
        "-o",
        str(out_exe),
        *([] if args.console else ["-mwindows"]),
        "-static",
        *(["-s"] if args.release else []),
        "-Wl,--major-os-version,6,--minor-os-version,0",
        "-Wl,--major-subsystem-version,6,--minor-subsystem-version,0",
        "-Wl,--dynamicbase,--high-entropy-va,--nxcompat,--tsaware",
        "-luser32",
        "-lgdi32",
        "-lwinmm",
        "-lm",
    ]
    print(f"Linking {len(all_objs)} object files -> {out_exe} ...")
    p = subprocess.run(link_cmd, cwd=str(ROOT), capture_output=True, text=True)
    if p.returncode != 0:
        print("LINK FAILED:\n" + p.stdout + p.stderr)
        return p.returncode

    for dll in ANGLE_DLLS:
        src = ANGLE_SRC_DIR / dll
        dst = BUILD_DIR / dll
        if src.exists() and (not dst.exists() or dst.stat().st_size != src.stat().st_size):
            shutil.copy2(src, dst)
            print(f"Copied {dll} -> {dst}")

    print(f"Build succeeded in {time.time() - t0:.1f}s -> {out_exe} ({out_exe.stat().st_size:,} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
