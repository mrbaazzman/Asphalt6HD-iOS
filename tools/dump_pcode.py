"""Run Ghidra FixProgram, verify post-fix __text census, and dump full P-code TSV."""
from __future__ import annotations

import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENTRIES_TSV = os.path.join(ROOT, "analysis", "reports", "census-entries.tsv")
REPORTS_DIR = os.path.join(ROOT, "analysis", "reports")
PCODE_TSV = os.path.join(REPORTS_DIR, "pcode_all.tsv")
RAW_TSV = os.path.join(REPORTS_DIR, "instruction-census-raw.tsv")

A6_PROJ_DIR = "/home/baz/work/a6_proj"
A6_PROJ_NAME = "A6"


def win_to_wsl(p: str) -> str:
    p = os.path.abspath(p).replace("\\", "/")
    if len(p) >= 2 and p[1] == ":":
        return f"/mnt/{p[0].lower()}{p[2:]}"
    return p


def main() -> int:
    if not os.path.isfile(ENTRIES_TSV):
        import instruction_census
        instruction_census.build_entries_tsv()

    wsl_scripts = win_to_wsl(os.path.join(ROOT, "recomp", "ghidra_scripts"))
    wsl_entries = win_to_wsl(ENTRIES_TSV)
    wsl_reports = win_to_wsl(REPORTS_DIR)
    wsl_pcode = win_to_wsl(PCODE_TSV)

    cmd = (
        f"/home/baz/tools/ghidra_12.2_PUBLIC/support/analyzeHeadless {A6_PROJ_DIR} {A6_PROJ_NAME} "
        f"-process -noanalysis -scriptPath '{wsl_scripts}' "
        f"-postScript FixProgram.java '{wsl_entries}' "
        f"-postScript CensusText.java '{wsl_entries}' '{wsl_reports}' "
        f"-postScript DumpSwitches.java '{wsl_reports}/switches.tsv' "
        f"-postScript DumpPcode.java '/tmp/pcode_all.tsv' && "
        f"mv -f /tmp/pcode_all.tsv '{wsl_pcode}'"
    )
    print("Running FixProgram + CensusText + DumpSwitches + DumpPcode in WSL Ghidra...")
    res = subprocess.run(["wsl", "-e", "bash", "-c", cmd], text=True)
    if res.returncode != 0:
        print("FAILED: analyzeHeadless exited", res.returncode)
        return res.returncode

    print("--- Post-Fix Summary ---")
    for ln in open(RAW_TSV, encoding="utf-8"):
        if ln.startswith("SUMMARY\t"):
            print(" ", ln.strip())
    sz = os.path.getsize(PCODE_TSV)
    print(f"pcode_all.tsv: {sz:,} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
