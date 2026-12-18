"""Re-run CensusText, DumpSwitches, and DumpPcode on the existing analyzed Ghidra project."""
from __future__ import annotations
import os, subprocess
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPORTS = os.path.join(ROOT, "analysis", "reports")
ENTRIES = os.path.join(REPORTS, "census-entries.tsv")
PCODE = os.path.join(REPORTS, "pcode_all.tsv")
def win_to_wsl(p):
    p = os.path.abspath(p).replace("\\", "/")
    return f"/mnt/{p[0].lower()}{p[2:]}" if len(p) >= 2 and p[1] == ":" else p
def main():
    scripts = win_to_wsl(os.path.join(ROOT, "recomp", "ghidra_scripts"))
    cmd = (
        "/home/baz/tools/ghidra_12.2_PUBLIC/support/analyzeHeadless /home/baz/work/a6_proj A6 "
        f"-process -noanalysis -scriptPath '{scripts}' "
        f"-postScript CensusText.java '{win_to_wsl(ENTRIES)}' '{win_to_wsl(REPORTS)}' "
        f"-postScript DumpSwitches.java '{win_to_wsl(os.path.join(REPORTS,'switches.tsv'))}' "
        f"-postScript DumpPcode.java '/tmp/pcode_all.tsv' && "
        f"mv -f /tmp/pcode_all.tsv '{win_to_wsl(PCODE)}'"
    )
    res = subprocess.run(["wsl", "-e", "bash", "-c", cmd], text=True)
    return res.returncode
if __name__ == "__main__":
    raise SystemExit(main())
