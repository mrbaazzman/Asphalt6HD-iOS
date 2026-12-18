"""Analyze pcode_all.tsv coverage: opcodes, CALLOTHER userops, registers, branches, SJLJ & switches."""
from __future__ import annotations

import json
import os
import sys
from collections import Counter, defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "recomp"))
import pcode

PCODE_TSV = os.path.join(ROOT, "analysis", "reports", "pcode_all.tsv")
CENSUS_JSON = os.path.join(ROOT, "analysis", "reports", "macho-census.json")
OUT_MD = os.path.join(ROOT, "analysis", "reports", "pcode-coverage.md")


def main() -> int:
    mc = json.load(open(CENSUS_JSON, encoding="utf-8"))
    stub_vas = {s["stub_va"]: s for s in mc["stubs"]}

    regs, userops = pcode.parse_header(PCODE_TSV)
    op_counts = Counter()
    op_shapes = defaultdict(Counter)
    userop_sigs = defaultdict(Counter)
    unknown_regs = Counter()
    all_varnode_sizes = Counter()
    cross_branches = []
    bad_cbranch = []
    call_cats = Counter()
    branchind_mnems = Counter()
    unresolved_branchind = []
    all_fn_entries = set()

    # Pass 1: collect all function entries quickly
    n_funcs = 0
    n_insns = 0
    n_ops = 0
    for fn in pcode.iter_functions(PCODE_TSV):
        all_fn_entries.add(fn.entry)
        n_funcs += 1
    print(f"Pass 1 entries collected: {n_funcs}")

    # Pass 2: detailed census
    for fn in pcode.iter_functions(PCODE_TSV):
        fn_vas = {ins.va for ins in fn.insns}
        for ins in fn.insns:
            n_insns += 1
            for op in ins.ops:
                n_ops += 1
                op_counts[op.op] += 1
                if op.out:
                    all_varnode_sizes[(op.out.space, op.out.size)] += 1
                    if op.out.space == "reg" and op.out.name == "?":
                        unknown_regs[(op.out.offset, op.out.size)] += 1
                for v in op.inputs:
                    all_varnode_sizes[(v.space, v.size)] += 1
                    if v.space == "reg" and v.name == "?":
                        unknown_regs[(v.offset, v.size)] += 1

                if op.op.startswith("CALLOTHER:"):
                    osig = (
                        f"out={op.out.size if op.out else None}",
                        tuple((v.space, v.size) for v in op.inputs[1:]),
                    )
                    userop_sigs[op.op][osig] += 1
                else:
                    shape = (
                        op.out.size if op.out else None,
                        tuple(v.size for v in op.inputs),
                    )
                    op_shapes[op.op][shape] += 1

                if op.op in ("BRANCH", "CBRANCH"):
                    dst = op.inputs[0]
                    if dst.space == "c":
                        # Relative internal pcode op jump
                        target_seq = op.seq + (dst.offset if dst.offset < 0x80000000 else dst.offset - 0x100000000)
                        if not (0 <= target_seq <= len(ins.ops)):
                            bad_cbranch.append((fn.entry, ins.va, op.seq, dst.offset, len(ins.ops)))
                    elif dst.space == "ram":
                        if dst.offset not in fn_vas:
                            cross_branches.append((fn.entry, ins.va, ins.asm, dst.offset, dst.offset in all_fn_entries, dst.offset in stub_vas))
                    else:
                        bad_cbranch.append((fn.entry, ins.va, op.seq, dst.space, dst.offset))
                elif op.op == "CALL":
                    dst = op.inputs[0]
                    if dst.space == "ram":
                        if dst.offset in stub_vas:
                            call_cats[f"stub:{stub_vas[dst.offset]['kind']}"] += 1
                        elif dst.offset in all_fn_entries:
                            call_cats["internal_fn"] += 1
                        else:
                            call_cats["MISSING_CALL_TARGET"] += 1
                            if len(unresolved_branchind) < 20:
                                unresolved_branchind.append(("MISSING_CALL", fn.entry, ins.va, dst.offset, ins.asm))
                elif op.op == "BRANCHIND":
                    branchind_mnems[ins.asm.split(" ", 1)[0]] += 1
                    # Verify if indirect jump or switch

    lines = [
        "# P-Code & Coverage Report (`pcode_all.tsv`)",
        "",
        "## 1. Global Totals",
        f"- **Functions:** `{n_funcs:,}`",
        f"- **Instructions:** `{n_insns:,}`",
        f"- **P-code ops:** `{n_ops:,}`",
        f"- **Call targets:** `{dict(call_cats)}`",
        f"- **Bad internal const CBRANCH:** `{len(bad_cbranch)}`",
        f"- **Cross-function BRANCH/CBRANCH:** `{len(cross_branches)}` (tail calls / inter-function branches)",
        f"- **Unnamed register offsets (`reg:?`):** `{len(unknown_regs)}`",
        "",
        "## 2. Varnode Spaces & Sizes",
    ]
    for (sp, sz), cnt in sorted(all_varnode_sizes.items()):
        lines.append(f"- `{sp}` size `{sz}`: {cnt:,}")

    lines += ["", "## 3. All P-Code Opcodes", "| Opcode | Count | Shapes `(out_sz, (in_sizes...))` |", "|---|---:|---|"]
    for opc, cnt in op_counts.most_common():
        if opc.startswith("CALLOTHER:"):
            continue
        sh_str = ", ".join(f"`{k}`:{v}" for k, v in op_shapes[opc].most_common(6))
        lines.append(f"| `{opc}` | {cnt:,} | {sh_str} |")

    lines += ["", "## 4. All `CALLOTHER` Userops", "| Userop | Count | Signatures |", "|---|---:|---|"]
    for uo, sigs in sorted(userop_sigs.items(), key=lambda kv: -sum(kv[1].values())):
        cnt = sum(sigs.values())
        sstr = ", ".join(f"`{k}`:{v}" for k, v in sigs.most_common(5))
        lines.append(f"| `{uo}` | {cnt:,} | {sstr} |")

    lines += ["", "## 5. `BRANCHIND` Mnemonic Distribution"]
    for mn, cnt in branchind_mnems.most_common():
        lines.append(f"- `{mn}`: {cnt:,}")

    lines += ["", "## 6. Unnamed Register Offsets (`reg:?`)"]
    for (off, sz), cnt in unknown_regs.most_common():
        # Find overlapping named base register
        holders = [rn for rn, (ro, rs, _) in regs.items() if ro <= off and off + sz <= ro + rs]
        lines.append(f"- offset `0x{off:x}` size `{sz}`: {cnt:,} refs (inside {holders[:4]})")

    lines += ["", f"## 7. Cross-Function Branches ({len(cross_branches)} total, sample 40)"]
    cross_stats = Counter((in_fn, is_stub) for _, _, _, _, in_fn, is_stub in cross_branches)
    lines.append(f"- Breakdown `(is_fn_entry, is_stub)`: `{dict(cross_stats)}`")
    for fn_e, iva, asm, dst, in_fn, is_stub in cross_branches[:40]:
        lines.append(f"- `0x{fn_e:08x}` @ `0x{iva:08x}` (`{asm}`) -> `0x{dst:08x}` fn={in_fn} stub={is_stub}")

    with open(OUT_MD, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Wrote {OUT_MD}")
    print(f"Unique opcodes={len([k for k in op_counts if not k.startswith('CALLOTHER:')])}, userops={len(userop_sigs)}, unknown_regs={len(unknown_regs)}, cross_branches={len(cross_branches)} ({dict(cross_stats)}), calls={dict(call_cats)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
