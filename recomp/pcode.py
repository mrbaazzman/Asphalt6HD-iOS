"""Streaming parser for analysis/reports/pcode_all.tsv."""
from __future__ import annotations

from dataclasses import dataclass
from typing import Iterator


@dataclass(slots=True)
class Varnode:
    space: str      # "reg", "c", "u", "ram", or other space
    name: str | None
    offset: int
    size: int

    @classmethod
    def parse(cls, tok: str) -> "Varnode":
        if tok == "-":
            raise ValueError("Cannot parse '-' as Varnode")
        parts = tok.split(":")
        sp = parts[0]
        if sp == "reg":
            return cls("reg", parts[1], int(parts[2], 16), int(parts[3]))
        return cls(sp, None, int(parts[1], 16), int(parts[2]))


@dataclass(slots=True)
class PcodeOp:
    seq: int
    op: str
    out: Varnode | None
    inputs: list[Varnode]


@dataclass(slots=True)
class Instruction:
    va: int
    length: int
    thumb: bool
    flow: str
    asm: str
    ops: list[PcodeOp]


@dataclass(slots=True)
class FunctionPcode:
    entry: int
    thumb: bool
    name: str
    insns: list[Instruction]


def parse_header(path: str) -> tuple[dict[str, tuple[int, int, int]], dict[int, str]]:
    regs: dict[str, tuple[int, int, int]] = {}
    userops: dict[int, str] = {}
    with open(path, "r", encoding="utf-8") as f:
        for ln in f:
            if ln.startswith("REG\t"):
                _, name, off_h, sz_s, base_s = ln.rstrip("\n").split("\t")
                regs[name] = (int(off_h, 16), int(sz_s), int(base_s))
            elif ln.startswith("UOP\t"):
                _, uid_s, uname = ln.rstrip("\n").split("\t", 2)
                userops[int(uid_s)] = uname
            elif ln.startswith("F\t"):
                break
    return regs, userops


def iter_functions(path: str) -> Iterator[FunctionPcode]:
    cur_fn: FunctionPcode | None = None
    cur_insn: Instruction | None = None
    with open(path, "r", encoding="utf-8") as f:
        for ln in f:
            c0 = ln[0]
            if c0 == "P":
                parts = ln.rstrip("\n").split("\t")
                seq = int(parts[1])
                op = parts[2]
                out = None if parts[3] == "-" else Varnode.parse(parts[3])
                ins = [Varnode.parse(t) for t in parts[4].split(" ") if t]
                cur_insn.ops.append(PcodeOp(seq, op, out, ins))
            elif c0 == "I":
                parts = ln.rstrip("\n").split("\t", 5)
                cur_insn = Instruction(
                    va=int(parts[1], 16),
                    length=int(parts[2]),
                    thumb=(parts[3] == "1"),
                    flow=parts[4],
                    asm=parts[5],
                    ops=[],
                )
                cur_fn.insns.append(cur_insn)
            elif c0 == "F":
                if cur_fn is not None:
                    yield cur_fn
                parts = ln.rstrip("\n").split("\t", 3)
                cur_fn = FunctionPcode(
                    entry=int(parts[1], 16),
                    thumb=(parts[2] == "1"),
                    name=parts[3],
                    insns=[],
                )
                cur_insn = None
            elif c0 in ("R", "U"):
                continue
        if cur_fn is not None:
            yield cur_fn
