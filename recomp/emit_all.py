"""Emit all functions in pcode_all.tsv to build/gen/chunk_*.c, recomp_decls.h, and table.c."""
from __future__ import annotations

import json
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "recomp"))
import emit_c
import pcode

PCODE_TSV = os.path.join(ROOT, "analysis", "reports", "pcode_all.tsv")
CENSUS_JSON = os.path.join(ROOT, "analysis", "reports", "macho-census.json")
SWITCHES_TSV = os.path.join(ROOT, "analysis", "reports", "switches.tsv")
GEN_DIR = os.path.join(ROOT, "build", "gen")
FUNCS_PER_CHUNK = 150


def main() -> int:
    t0 = time.time()
    mc = json.load(open(CENSUS_JSON, encoding="utf-8"))
    stub_info = {s["stub_va"]: s for s in mc["stubs"]}
    switches = emit_c.load_switches(SWITCHES_TSV)

    print("Loading pcode_all.tsv...")
    fns: list[pcode.FunctionPcode] = []
    fn_entries: set[int] = set()
    insn_by_va: dict[int, pcode.Instruction] = {}
    for fn in pcode.iter_functions(PCODE_TSV):
        fns.append(fn)
        fn_entries.add(fn.entry)
        for ins in fn.insns:
            insn_by_va[ins.va] = ins

    print(f"Loaded {len(fns)} functions, {len(insn_by_va)} instructions in {time.time() - t0:.1f}s")
    idx = emit_c.ProgramIndex(fn_entries, insn_by_va, stub_info, switches)

    os.makedirs(GEN_DIR, exist_ok=True)
    # Remove stale chunks if any
    for fn_old in os.listdir(GEN_DIR):
        if fn_old.startswith("chunk_") and fn_old.endswith(".c"):
            os.remove(os.path.join(GEN_DIR, fn_old))

    decls_path = os.path.join(GEN_DIR, "recomp_decls.h")
    with open(decls_path, "w", encoding="utf-8") as df:
        df.write("#ifndef RECOMP_DECLS_H\n#define RECOMP_DECLS_H\n#include \"runtime/cpu.h\"\n")
        for fn in fns:
            df.write(f"void fn_{fn.entry:08x}(Cpu *c, uint8_t *mem);\n")
        df.write("#endif\n")

    n_chunks = (len(fns) + FUNCS_PER_CHUNK - 1) // FUNCS_PER_CHUNK
    t1 = time.time()
    for ci in range(n_chunks):
        batch = fns[ci * FUNCS_PER_CHUNK : (ci + 1) * FUNCS_PER_CHUNK]
        cpath = os.path.join(GEN_DIR, f"chunk_{ci:03d}.c")
        with open(cpath, "w", encoding="utf-8", buffering=1 << 18) as cf:
            cf.write('#include "runtime/cpu.h"\n#include "runtime/mem.h"\n#include "recomp_decls.h"\n#include <stdio.h>\n#include <stdlib.h>\n\n')
            for fn in batch:
                cf.write(emit_c.emit_function(fn, idx))
                cf.write("\n\n")
        if (ci + 1) % 20 == 0 or ci + 1 == n_chunks:
            print(f"  Emitted {ci + 1}/{n_chunks} chunks ({time.time() - t1:.1f}s)")

    # Write table.c mapping every compiled fn + external stubs + weak_internal stubs
    table_path = os.path.join(GEN_DIR, "table.c")
    with open(table_path, "w", encoding="utf-8") as tf:
        tf.write('#include "recomp_decls.h"\n#include <stdint.h>\n\n')
        tf.write("typedef struct { uint32_t va; recomp_fn_t fn; } RecompFnEntry;\n")
        tf.write("typedef struct { uint32_t stub_va; uint32_t target_va; uint8_t kind; const char *sym; const char *dylib; } RecompStubEntry;\n\n")
        tf.write("const RecompFnEntry g_recomp_fns[] = {\n")
        for fn in fns:
            tf.write(f"    {{ 0x{fn.entry:08x}u, fn_{fn.entry:08x} }},\n")
        tf.write("};\n")
        tf.write(f"const uint32_t g_recomp_fn_count = {len(fns)}u;\n\n")

        tf.write("const RecompStubEntry g_recomp_stubs[] = {\n")
        for s in mc["stubs"]:
            kind_id = 0 if s["kind"] == "lazy" else (1 if s["kind"] == "bind" else 2)
            tva = (s.get("target_va") or 0) & ~1
            sym = (s.get("symbol") or "").replace("\\", "\\\\").replace('"', '\\"')
            dl = (s.get("dylib") or "").replace("\\", "\\\\").replace('"', '\\"')
            tf.write(f'    {{ 0x{s["stub_va"]:08x}u, 0x{tva:08x}u, {kind_id}u, "{sym}", "{dl}" }},\n')
        tf.write("};\n")
        tf.write(f"const uint32_t g_recomp_stub_count = {len(mc['stubs'])}u;\n")

    print(f"Done: {len(fns)} functions across {n_chunks} chunks + table.c in {time.time() - t0:.1f}s total.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
