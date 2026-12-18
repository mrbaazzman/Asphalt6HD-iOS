"""Generate __TEXT.__text byte coverage and instruction census via headless Ghidra."""
from __future__ import annotations

import json
import os
import struct
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MACHO_PATH = os.path.join(ROOT, "analysis", "work", "asphalt6_armv7.macho")
CENSUS_JSON = os.path.join(ROOT, "analysis", "reports", "macho-census.json")
ENTRIES_TSV = os.path.join(ROOT, "analysis", "reports", "census-entries.tsv")
RAW_TSV = os.path.join(ROOT, "analysis", "reports", "instruction-census-raw.tsv")
OUT_MD = os.path.join(ROOT, "analysis", "reports", "instruction-census.md")

# Analyzed Ghidra project (created by tools/ghidra_analyze.py)
A6_PROJ_DIR = "/home/baz/work/a6_proj"
A6_PROJ_NAME = "A6"


def win_to_wsl(p: str) -> str:
    p = os.path.abspath(p).replace("\\", "/")
    if len(p) >= 2 and p[1] == ":":
        return f"/mnt/{p[0].lower()}{p[2:]}"
    return p


def text_bounds() -> tuple[int, int]:
    j = json.load(open(CENSUS_JSON, encoding="utf-8"))
    sec = next(s for s in j["sections"] if s["seg"] == "__TEXT" and s["name"] == "__text")
    return sec["addr"], sec["addr"] + sec["size"]


def build_entries_tsv() -> dict:
    j = json.load(open(CENSUS_JSON, encoding="utf-8"))
    data = open(MACHO_PATH, "rb").read()
    text_sec = next(s for s in j["sections"] if s["seg"] == "__TEXT" and s["name"] == "__text")
    foff, va0, size = text_sec["foff"], text_sec["addr"], text_sec["size"]
    tbytes = data[foff : foff + size]

    lines = []
    for e in j["text_exports"]:
        lines.append(f"export\t{e['va'] & ~1:x}\t{e['name']}\t{'T' if (e['va'] & 1) else 'A'}")
    for va in j["mod_init_func"]:
        lines.append(f"modinit\t{va & ~1:x}\tmod_init")
    for c in j["objc_classes"]:
        for m in c["methods"] + c.get("class_methods", []):
            lines.append(f"objc\t{m['imp'] & ~1:x}\t{c['name']}::{m['name']}\t{'T' if (m['imp'] & 1) else 'A'}")
    sjlj_count = 0
    for off in range(0, len(tbytes) - 3, 4):
        if struct.unpack_from("<I", tbytes, off)[0] == 0xE28FF000:
            lines.append(f"sjlj\t{va0 + off:x}\tadd_pc_pc_0")
            sjlj_count += 1

    os.makedirs(os.path.dirname(ENTRIES_TSV), exist_ok=True)
    with open(ENTRIES_TSV, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return {"text_size": size, "sjlj_count": sjlj_count}


def main() -> int:
    build_entries_tsv()
    wsl_scripts = win_to_wsl(os.path.join(ROOT, "recomp", "ghidra_scripts"))
    wsl_entries = win_to_wsl(ENTRIES_TSV)
    wsl_outdir = win_to_wsl(os.path.join(ROOT, "analysis", "reports"))

    cmd = (
        f"/home/baz/tools/ghidra_12.2_PUBLIC/support/analyzeHeadless {A6_PROJ_DIR} {A6_PROJ_NAME} "
        f"-process -noanalysis -scriptPath '{wsl_scripts}' "
        f"-postScript CensusText.java '{wsl_entries}' '{wsl_outdir}'"
    )
    print("Running Ghidra CensusText...")
    res = subprocess.run(["wsl", "-e", "bash", "-c", cmd], text=True, check=False)
    if res.returncode != 0 or not os.path.isfile(RAW_TSV):
        print("FAILED: analyzeHeadless exited with", res.returncode)
        return 1

    summary = {}
    orphan_runs = []
    undef_runs = []
    misses = []
    mnems = []
    for ln in open(RAW_TSV, encoding="utf-8"):
        parts = ln.rstrip("\n").split("\t")
        tag = parts[0]
        if tag == "SUMMARY":
            summary[parts[1]] = parts[2:]
        elif tag == "ORPHAN_RUN":
            orphan_runs.append(parts[1:])
        elif tag == "UNDEF_RUN":
            undef_runs.append(parts[1:])
        elif tag.startswith("MISS_"):
            misses.append(parts)
        elif tag == "MNEM":
            mnems.append((parts[1], int(parts[2]), int(parts[3])))

    mnems.sort(key=lambda x: -x[1])
    total_b = int(summary["text_total_bytes"][0])
    instr_b = int(summary["instr_bytes"][0])
    in_fn_b = int(summary["instr_in_func_bytes"][0])
    orp_b = int(summary["instr_orphan_bytes"][0])
    data_b = int(summary["data_bytes"][0])
    undef_b = int(summary["undef_bytes"][0])
    sj = summary["sjlj_total"]
    t0, t1 = text_bounds()

    md = [
        "# `__TEXT.__text` Instruction & Coverage Census (Pre-Fix Ghidra Baseline)",
        "",
        f"## 1. Byte Coverage Breakdown (`0x{t0:08x} .. 0x{t1:08x}`)",
        f"- **Total `__TEXT.__text`:** `{total_b:,}` B (`100.00%`)",
        f"- **Disassembled instructions:** `{int(summary['instr_count'][0]):,}` instrs (`{int(summary['arm_instr_count'][0]):,}` ARM + `{int(summary['thumb_instr_count'][0]):,}` Thumb), `{instr_b:,}` B (`{100.0 * instr_b / total_b:.2f}%`)",
        f"  - Inside `Function` bodies (`{int(summary['func_count'][0]):,}` funcs): `{in_fn_b:,}` B (`{100.0 * in_fn_b / instr_b:.2f}%` of instructions)",
        f"  - **Orphan instructions OUTSIDE any Function:** `{int(summary['instr_orphan_count'][0]):,}` instrs across `{int(summary['orphan_runs'][0]):,}` runs = **`{orp_b:,}` B**",
        f"- **Defined Data (literal pools / switch tables):** `{data_b:,}` B (`{100.0 * data_b / total_b:.2f}%`)",
        f"- **Undefined Bytes (`{int(summary['undef_runs'][0]):,}` gaps):** **`{undef_b:,}` B** (`{100.0 * undef_b / total_b:.2f}%`)",
        "",
        "## 2. Entrypoint & SJLJ Coverage Gaps (Actionable Before P-Code Dump)",
        f"- **Text Exports (`{summary['exports_total'][0]}`):** missing `Function` at entry = **`{summary['exports_total'][2]}`**",
        f"- **`__mod_init_func` (`{summary['modinit_total'][0]}`):** missing `Function` at entry = **`{summary['modinit_total'][2]}`**",
        f"- **ObjC IMPs (`{summary['objc_total'][0]}`):** missing `Function` at entry = **`{summary['objc_total'][2]}`**",
        f"- **SJLJ `add pc, pc, #0` (`{sj[0]}` sites):** `va+4` in func=`{sj[2]}`, `va+8` same func=`{sj[4]}`, `va+8` other func=`{sj[6]}`, `va+8` orphan=`{sj[8]}`, `va+8` UNDEF=`{sj[10]}`",
        "",
        "## 3. Top 30 Instruction Mnemonics",
        "| Mnemonic | Count | Bytes |",
        "|---|---:|---:|",
    ]
    for m, c, b in mnems[:30]:
        md.append(f"| `{m}` | {c:,} | {b:,} |")

    md += ["", "## 4. Largest Orphan Instruction Runs (Sample Top 20)"]
    orphan_runs.sort(key=lambda r: -int(r[2]))
    for r in orphan_runs[:20]:
        md.append(f"- `{r[0]}..{r[1]}` ({r[2]} B, {r[3]} instrs)")

    md += ["", "## 5. Largest Undefined Gaps in `__TEXT.__text` (Sample Top 20)"]
    for r in undef_runs[:20]:
        md.append(f"- `{r[0]}..{r[1]}` ({r[2]} B)")

    md += ["", "## 6. Missing Function Entry Samples (First 40)"]
    for m in misses[:40]:
        md.append("- " + " | ".join(m))

    with open(OUT_MD, "w", encoding="utf-8") as f:
        f.write("\n".join(md) + "\n")
    print(f"Wrote {OUT_MD}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
