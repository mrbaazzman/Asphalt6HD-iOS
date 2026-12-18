"""Toolchain and workspace prerequisite discovery for Asphalt6HD-iOS."""
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IPA_PATH = os.path.join(ROOT, "Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa")
APP_DIR = os.path.join(ROOT, "analysis", "ipa_extract", "Payload", "Asphalt6.app")
MACHO_FAT_PATH = os.path.join(APP_DIR, "Asphalt6")
MACHO_PATH = os.path.join(ROOT, "analysis", "work", "asphalt6_armv7.macho")


def find_gcc() -> str | None:
    on_path = shutil.which("gcc")
    if on_path:
        return on_path
    winget = os.path.expandvars(r"%LOCALAPPDATA%\Microsoft\WinGet\Packages")
    for pat in [
        os.path.join(winget, "BrechtSanders.WinLibs*", "mingw64", "bin", "gcc.exe"),
        r"C:\mingw64\bin\gcc.exe",
        r"C:\msys64\mingw64\bin\gcc.exe",
    ]:
        hits = sorted(glob.glob(pat))
        if hits:
            return hits[0]
    return None


def find_angle_dir() -> str | None:
    env_dir = os.environ.get("ASPHALT6_ANGLE_DIR")
    candidates = []
    if env_dir:
        candidates.append(env_dir)
    candidates.extend([
        os.path.join(ROOT, "build"),
        os.path.join(ROOT, "third_party", "angle"),
        os.path.join(ROOT, "third_party", "angle", "bin"),
    ])
    for d in candidates:
        if d and os.path.isfile(os.path.join(d, "libGLESv2.dll")):
            return d
    return None


def check_wsl_ghidra() -> str | None:
    try:
        out = subprocess.check_output(
            ["wsl", "-e", "bash", "-c", "ls -1 /home/baz/tools/ghidra_*/support/analyzeHeadless 2>/dev/null | head -n 1"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
        return out or None
    except Exception:
        return None


def main() -> int:
    gcc = find_gcc()
    angle = find_angle_dir()
    ghidra = check_wsl_ghidra()
    ok = True
    for label, val in [
        ("IPA", IPA_PATH if os.path.isfile(IPA_PATH) else None),
        ("Fat Mach-O", MACHO_FAT_PATH if os.path.isfile(MACHO_FAT_PATH) else None),
        ("armv7 slice", MACHO_PATH if os.path.isfile(MACHO_PATH) else None),
        ("WinLibs GCC", gcc),
        ("Python", sys.executable),
        ("WSL Ghidra", ghidra),
        ("ANGLE DLLs", angle),
    ]:
        print(f"  {label:<14}: {val or 'MISSING'}")
        if not val:
            ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
