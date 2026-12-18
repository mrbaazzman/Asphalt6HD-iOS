#!/usr/bin/env python3
"""Build the x64 .NET 4 WinForms installer for Asphalt 6 HD (iOS v1.1.6) via Microsoft csc.exe.

Matches the AV-friendly Android recomp installer packaging: default rsrc-stored
keeps .text tiny and .rsrc entropy natural (uncompressed stored ZIP payload,
101 RCDATA), with valid icon/manifest/version resources and PE checksum.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GCC_DIR = Path(
    r"C:\Users\Baz\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin"
)


def find_csc() -> Path:
    if os.environ.get("CSC"):
        return Path(os.environ["CSC"])
    for pat in (
        r"C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe",
        r"C:\Windows\Microsoft.NET\Framework\v4.0.30319\csc.exe",
    ):
        p = Path(pat)
        if p.exists():
            return p
    found = shutil.which("csc.exe")
    if found:
        return Path(found)
    raise FileNotFoundError("Could not locate Microsoft .NET csc.exe")


def find_windres() -> str:
    found = shutil.which("windres")
    if found:
        return found
    candidate = GCC_DIR / "windres.exe"
    if candidate.exists():
        return str(candidate)
    raise FileNotFoundError("Could not locate windres")


def write_payload_zip(zip_path: Path, payload_items, compressed: bool) -> None:
    comp = zipfile.ZIP_DEFLATED if compressed else zipfile.ZIP_STORED
    kwargs = {"compresslevel": 6} if compressed else {}
    with zipfile.ZipFile(zip_path, "w", compression=comp, **kwargs) as zf:
        for name, src in payload_items:
            zf.write(src, name)


def apply_pe_checksum(exe_path: Path, os_major: int = 6) -> None:
    import pefile

    pe = pefile.PE(str(exe_path))
    if os_major > 0:
        pe.OPTIONAL_HEADER.MajorOperatingSystemVersion = os_major
        pe.OPTIONAL_HEADER.MinorOperatingSystemVersion = 0
    pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
    data = pe.write()
    pe.close()
    exe_path.write_bytes(data)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build Asphalt6_Installer.exe for iOS Asphalt 6 HD v1.1.6")
    ap.add_argument("--out", default=str(ROOT / "build" / "installer"),
                    help="Output directory for Asphalt6_Installer.exe")
    ap.add_argument("--package", choices=("rsrc-stored", "rsrc-zip"), default="rsrc-stored",
                    help="Packaging mode (default rsrc-stored keeps .text tiny & entropy natural)")
    ap.add_argument("--skip-game-build", action="store_true",
                    help="Use existing build/release/asphalt6.exe without rebuilding the game")
    args = ap.parse_args()

    portable_exe = ROOT / "build" / "release" / "asphalt6.exe"
    if not args.skip_game_build or not portable_exe.exists():
        rc = subprocess.run([sys.executable, str(ROOT / "tools" / "build_win.py"), "--release"], cwd=str(ROOT)).returncode
        if rc != 0:
            return rc
    if not portable_exe.exists():
        print(f"ERROR missing release game executable: {portable_exe}")
        return 1

    payload_items = [
        ("Asphalt6.exe",       portable_exe),
        ("guest.bin",          ROOT / "build" / "guest.bin"),
        ("libEGL.dll",         ROOT / "build" / "libEGL.dll"),
        ("libGLESv2.dll",      ROOT / "build" / "libGLESv2.dll"),
        ("d3dcompiler_47.dll", ROOT / "build" / "d3dcompiler_47.dll"),
    ]
    for name, src in payload_items:
        if not src.exists():
            print(f"ERROR missing runtime file for {name}: {src}")
            return 1

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    stale_payload = out_dir / "payload"
    if stale_payload.is_dir():
        shutil.rmtree(stale_payload)

    icon_src = ROOT / "build" / "asphalt6_icon.ico"
    if not icon_src.exists():
        print(f"ERROR missing app icon: {icon_src} (run tools/build_win.py --force first)")
        return 1
    shutil.copy2(icon_src, ROOT / "build" / "installer_icon.ico")

    csc = find_csc()
    fx_dir = csc.parent
    setup_exe = out_dir / "Asphalt6_Installer.exe"
    src_cs = ROOT / "installer" / "Program.cs"
    rc_file = ROOT / "installer" / "setup.rc"
    res_file = ROOT / "build" / "setup.res"
    zip_stage = ROOT / "build" / "installer_payload.zip"

    write_payload_zip(zip_stage, payload_items, compressed=(args.package == "rsrc-zip"))
    rc_rel = os.path.relpath(rc_file, ROOT)
    res_rel = os.path.relpath(res_file, ROOT)
    wr = subprocess.run(
        [find_windres(), "-I", "installer", "-I", "build", "-DINCLUDE_RCDATA",
         rc_rel, "-O", "res", "-o", res_rel],
        cwd=str(ROOT), capture_output=True, text=True,
    )
    if wr.returncode != 0:
        print(f"FAIL windres\n{wr.stdout}\n{wr.stderr}")
        return 1

    cmd = [
        str(csc),
        "/nologo",
        "/target:winexe",
        "/platform:x64",
        "/subsystemversion:6.00",
        "/highentropyva+",
        "/optimize+",
        "/debug-",
        f"/win32res:{res_file}",
        f"/out:{setup_exe}",
        f"/lib:{fx_dir}",
        "/r:System.dll",
        "/r:System.Drawing.dll",
        "/r:System.Windows.Forms.dll",
        "/r:System.IO.Compression.dll",
        "/r:System.IO.Compression.FileSystem.dll",
        str(src_cs),
    ]
    r = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
    if r.returncode != 0:
        print(f"FAIL csc\n{r.stdout}\n{r.stderr}")
        return 1

    apply_pe_checksum(setup_exe, os_major=6)

    for tmp in (zip_stage, res_file, ROOT / "build" / "installer_icon.ico"):
        try:
            tmp.unlink()
        except OSError:
            pass

    print(f"built {args.package} {setup_exe} ({setup_exe.stat().st_size:,} B via {csc})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
