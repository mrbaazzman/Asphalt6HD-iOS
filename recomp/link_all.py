"""Compile all build/gen/chunk_*.c and table.c in parallel using WinLibs GCC."""
from __future__ import annotations

import concurrent.futures
import glob
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hostinfo
import prereq

GEN_DIR = os.path.join(ROOT, "build", "gen")
OBJ_DIR = os.path.join(ROOT, "build", "obj")


def compile_one(args: tuple[str, str, str, list[str]]) -> tuple[str, int, str]:
    gcc, src, obj, flags = args
    if os.path.isfile(obj) and os.path.getmtime(obj) >= os.path.getmtime(src):
        return (os.path.basename(src), 0, "cached")
    cmd = [gcc, *flags, "-c", src, "-o", obj]
    res = subprocess.run(cmd, capture_output=True, text=True)
    return (os.path.basename(src), res.returncode, (res.stderr or "") + (res.stdout or ""))


def main() -> int:
    gcc = prereq.find_gcc()
    if not gcc:
        print("ERROR: WinLibs GCC not found")
        return 1
    os.makedirs(OBJ_DIR, exist_ok=True)
    sources = sorted(glob.glob(os.path.join(GEN_DIR, "chunk_*.c")))
    table_c = os.path.join(GEN_DIR, "table.c")
    if os.path.isfile(table_c):
        sources.append(table_c)
    if not sources:
        print("ERROR: No sources in build/gen/")
        return 1

    flags = ["-std=c11", "-O2", "-fno-ident", "-march=x86-64", "-mtune=generic", "-I" + ROOT, "-I" + GEN_DIR, "-Wall", "-Wextra", "-Wno-unused-but-set-variable"]
    jobs = hostinfo.jobs(per_job_gb=1.0, hard_max=8)
    print(f"Compiling {len(sources)} TUs with {jobs} workers ({hostinfo.describe()})...")
    t0 = time.time()
    tasks = []
    for s in sources:
        obj = os.path.join(OBJ_DIR, os.path.splitext(os.path.basename(s))[0] + ".o")
        tasks.append((gcc, s, obj, flags))

    failed = 0
    done = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for name, rc, msg in ex.map(compile_one, tasks):
            done += 1
            if rc != 0:
                failed += 1
                print(f"FAIL {name}:\n{msg[:1000]}")
                if failed >= 5:
                    break
            elif done % 20 == 0 or done == len(tasks):
                print(f"  [{done}/{len(tasks)}] {time.time() - t0:.1f}s")

    print(f"Compile finished in {time.time() - t0:.1f}s: ok={done - failed}, failed={failed}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
