"""P-code -> C11 translator for Asphalt6HD-iOS (ARMv7 + Thumb-2 + VFPv3/NEON)."""
from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pcode

U_TYPES = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t", 8: "uint64_t"}
S_TYPES = {1: "int8_t", 2: "int16_t", 4: "int32_t", 8: "int64_t"}
MASK_CONST = {1: 0xFF, 2: 0xFFFF, 4: 0xFFFFFFFF, 8: 0xFFFFFFFFFFFFFFFF}

LOW_REG_FIELDS = {
    "r0": "c->r0", "r1": "c->r1", "r2": "c->r2", "r3": "c->r3",
    "r4": "c->r4", "r5": "c->r5", "r6": "c->r6", "r7": "c->r7",
    "r8": "c->r8", "r9": "c->r9", "r10": "c->r10", "r11": "c->r11",
    "r12": "c->r12", "sp": "c->sp", "lr": "c->lr", "pc": "c->pc",
    "NG": "c->NG", "ZR": "c->ZR", "CY": "c->CY", "OV": "c->OV",
    "tmpNG": "c->tmpNG", "tmpZR": "c->tmpZR", "tmpCY": "c->tmpCY", "tmpOV": "c->tmpOV",
    "shift_carry": "c->shift_carry", "TB": "c->TB", "Q": "c->Q",
    "mult_addr": "c->mult_addr", "fpscr": "c->fpscr",
    "cpsr": "c->cpsr", "spsr": "c->spsr",
}


def load_switches(path: str) -> dict[int, list[int]]:
    sw: dict[int, list[int]] = {}
    if not os.path.isfile(path):
        return sw
    with open(path, "r", encoding="utf-8") as f:
        for ln in f:
            p = ln.rstrip("\n").split("\t")
            va = int(p[0], 16)
            targets = sorted({int(x, 16) for x in p[3].split(" ") if x})
            sw[va] = targets
    return sw


def expr_read(v: pcode.Varnode) -> str:
    if v.space == "c":
        val = v.offset & MASK_CONST[v.size]
        if v.size == 8:
            return f"0x{val:x}ULL"
        return f"({U_TYPES[v.size]})0x{val:x}U"
    if v.space == "u":
        return f"({U_TYPES[v.size]})u_{v.offset:x}"
    if v.space == "ram":
        return f"ld{v.size}(mem, 0x{v.offset:08x}u)"
    if v.space == "reg":
        if v.offset < 0x300:
            fld = LOW_REG_FIELDS[v.name]
            return f"({U_TYPES[v.size]}){fld}"
        voff = v.offset - 0x300
        if v.size == 4:
            return f"c->vfp.u32[{voff >> 2}]"
        if v.size == 8:
            return f"c->vfp.u64[{voff >> 3}]"
        if v.size == 2:
            return f"c->vfp.u16[{voff >> 1}]"
        return f"c->vfp.u8[{voff}]"
    raise ValueError(f"Unsupported read varnode space: {v}")


def lval_write(v: pcode.Varnode) -> tuple[str, str]:
    """Return (lvalue_str, cast_type_str) for assigning a varnode."""
    if v.space == "u":
        return f"u_{v.offset:x}", U_TYPES[v.size]
    if v.space == "reg":
        if v.offset < 0x300:
            return LOW_REG_FIELDS[v.name], U_TYPES[v.size]
        voff = v.offset - 0x300
        if v.size == 4:
            return f"c->vfp.u32[{voff >> 2}]", "uint32_t"
        if v.size == 8:
            return f"c->vfp.u64[{voff >> 3}]", "uint64_t"
        if v.size == 2:
            return f"c->vfp.u16[{voff >> 1}]", "uint16_t"
        return f"c->vfp.u8[{voff}]", "uint8_t"
    raise ValueError(f"Unsupported write varnode: {v}")


class ProgramIndex:
    def __init__(
        self,
        fn_entries: set[int],
        insn_by_va: dict[int, pcode.Instruction],
        stub_info: dict[int, dict],
        switches: dict[int, list[int]],
    ) -> None:
        self.fn_entries = fn_entries
        self.insn_by_va = insn_by_va
        self.stub_info = stub_info
        self.switches = switches
        self.weak_internal = {
            va: (info["target_va"] & ~1)
            for va, info in stub_info.items()
            if info["kind"] == "weak_internal" and info.get("target_va")
        }
        self.external_stubs = {
            va: info for va, info in stub_info.items() if info["kind"] in ("lazy", "bind")
        }


def collect_fn_insns(fn: pcode.FunctionPcode, idx: ProgramIndex) -> list[pcode.Instruction]:
    """Include fn.insns plus any cloned intra-function tail blocks for mid-fn cross-branches."""
    insns = list(fn.insns)
    have = {ins.va for ins in insns}
    q: list[int] = []

    def check_target(dst: int) -> None:
        if dst in have or dst in idx.stub_info or dst in idx.fn_entries:
            return
        if dst in idx.insn_by_va:
            q.append(dst)

    for ins in insns:
        if ins.va in idx.switches:
            for t in idx.switches[ins.va]:
                check_target(t)
        for op in ins.ops:
            if op.op in ("BRANCH", "CBRANCH") and op.inputs[0].space == "ram":
                check_target(op.inputs[0].offset)

    # BFS clone missing mid-function blocks
    while q:
        va = q.pop(0)
        if va in have or va in idx.fn_entries or va in idx.stub_info:
            continue
        ins = idx.insn_by_va.get(va)
        if ins is None:
            continue
        have.add(va)
        insns.append(ins)
        if ins.va in idx.switches:
            for t in idx.switches[ins.va]:
                check_target(t)
        uncond_term = False
        for op in ins.ops:
            if op.op in ("BRANCH", "CBRANCH") and op.inputs[0].space == "ram":
                check_target(op.inputs[0].offset)
            if op.op in ("BRANCH", "RETURN", "BRANCHIND"):
                uncond_term = True
        # Note: if conditional return/branch leaves fallthrough, also clone fallthrough
        # Simplest check: if last op is not unconditional BRANCH/RETURN/BRANCHIND
        last_op = ins.ops[-1].op if ins.ops else ""
        if last_op not in ("BRANCH", "RETURN", "BRANCHIND") and "TERMINATOR" not in ins.flow:
            check_target(ins.va + ins.length)
        elif not uncond_term and "TERMINATOR" not in ins.flow:
            check_target(ins.va + ins.length)

    return insns


def _branch_stmt(dst: int, fn_vas: set[int], idx: ProgramIndex) -> str:
    if dst in fn_vas:
        return f"goto L_{dst:08x};"
    if dst in idx.external_stubs:
        return f"call_import(c, mem, 0x{dst:08x}u); return;"
    if dst in idx.weak_internal:
        return f"call_target(c, mem, 0x{idx.weak_internal[dst]:08x}u); return;"
    if dst in idx.fn_entries:
        return f"call_target(c, mem, 0x{dst:08x}u); return;"
    raise RuntimeError(f"Unresolved branch target 0x{dst:08x}")


def _reads_pc_before_write(ins: pcode.Instruction) -> bool:
    written = False
    for op in ins.ops:
        for inp in op.inputs:
            if inp.space == "reg" and inp.name == "pc" and not written:
                return True
        if op.out and op.out.space == "reg" and op.out.name == "pc":
            written = True
    return False


def emit_function(fn: pcode.FunctionPcode, idx: ProgramIndex) -> str:
    insns = collect_fn_insns(fn, idx)
    # DumpPcode lists instructions sorted by address. If FixProgram extended a function
    # with a tail-called block below its entry VA, rotate so the entry instruction is
    # emitted first (the C function must begin at fn.entry).
    if insns and insns[0].va != fn.entry:
        for k, ins in enumerate(insns):
            if ins.va == fn.entry:
                insns = insns[k:] + insns[:k]
                break
    fn_vas = {ins.va for ins in insns}

    # Gather all needed unique variables and jump labels
    uniq_offsets: set[int] = set()
    needed_labels: set[int] = set()
    needed_intra_labels: set[tuple[int, int]] = set()

    for i, ins in enumerate(insns):
        next_va_in_list = insns[i + 1].va if i + 1 < len(insns) else None
        ft_va = ins.va + ins.length
        last_op = ins.ops[-1].op if ins.ops else ""
        if last_op not in ("BRANCH", "RETURN", "BRANCHIND") and next_va_in_list != ft_va and ft_va in fn_vas:
            needed_labels.add(ft_va)
        if ins.va in idx.switches:
            for t in idx.switches[ins.va]:
                if t in fn_vas:
                    needed_labels.add(t)
        for op in ins.ops:
            for v in ([op.out] if op.out else []) + op.inputs:
                if v.space == "u":
                    uniq_offsets.add(v.offset)
            if op.op in ("BRANCH", "CBRANCH"):
                dst = op.inputs[0]
                if dst.space == "ram" and dst.offset in fn_vas:
                    needed_labels.add(dst.offset)
                elif dst.space == "c":
                    d_off = dst.offset if dst.offset < 0x80000000 else dst.offset - 0x100000000
                    needed_intra_labels.add((ins.va, op.seq + d_off))

    lines: list[str] = [f"void fn_{fn.entry:08x}(Cpu *c, uint8_t *mem) {{"]
    lines.append("    (void)c; (void)mem;")
    for uoff in sorted(uniq_offsets):
        lines.append(f"    uint64_t u_{uoff:x} = 0;")

    # If cloned blocks sit non-contiguously, make sure entry is reached first: insns[0] is fn.entry
    for i, ins in enumerate(insns):
        if ins.va in needed_labels:
            lines.append(f"L_{ins.va:08x}:;")
        if _reads_pc_before_write(ins):
            hw_pc = ((ins.va & ~1) + 4) if ins.thumb else (ins.va + 8)
            lines.append(f"    c->pc = 0x{hw_pc:08x}u;")

        for op in ins.ops:
            if (ins.va, op.seq) in needed_intra_labels:
                lines.append(f"L_{ins.va:08x}_{op.seq}:;")

            opc = op.op
            out = op.out
            ins_list = op.inputs

            if opc == "COPY":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])});")
            elif opc == "LOAD":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})ld{out.size}(mem, (uint32_t)({expr_read(ins_list[1])}));")
            elif opc == "STORE":
                sz = ins_list[2].size
                lines.append(f"    st{sz}(mem, (uint32_t)({expr_read(ins_list[1])}), {expr_read(ins_list[2])});")
            elif opc == "INT_ADD":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} + {expr_read(ins_list[1])});")
            elif opc == "INT_SUB":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} - {expr_read(ins_list[1])});")
            elif opc == "INT_2COMP":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})(0 - {expr_read(ins_list[0])});")
            elif opc == "INT_NEGATE":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})(~({expr_read(ins_list[0])}));")
            elif opc == "INT_AND":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} & {expr_read(ins_list[1])});")
            elif opc == "INT_OR":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} | {expr_read(ins_list[1])});")
            elif opc == "INT_XOR":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} ^ {expr_read(ins_list[1])});")
            elif opc == "INT_MULT":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} * {expr_read(ins_list[1])});")
            elif opc == "INT_EQUAL":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)({expr_read(ins_list[0])} == {expr_read(ins_list[1])});")
            elif opc == "INT_NOTEQUAL":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)({expr_read(ins_list[0])} != {expr_read(ins_list[1])});")
            elif opc == "INT_LESS":
                lv, _ = lval_write(out)
                bits = ins_list[0].size * 8
                lines.append(f"    {lv} = p_lt{bits}({expr_read(ins_list[0])}, {expr_read(ins_list[1])});")
            elif opc == "INT_LESSEQUAL":
                lv, _ = lval_write(out)
                bits = ins_list[0].size * 8
                lines.append(f"    {lv} = p_le{bits}({expr_read(ins_list[0])}, {expr_read(ins_list[1])});")
            elif opc == "INT_SLESS":
                lv, _ = lval_write(out)
                st = S_TYPES[ins_list[0].size]
                lines.append(f"    {lv} = (uint8_t)(({st})({expr_read(ins_list[0])}) < ({st})({expr_read(ins_list[1])}));")
            elif opc == "INT_LEFT":
                lv, ty = lval_write(out)
                bits = out.size * 8
                lines.append(f"    {lv} = ({ty})p_shl{bits}({expr_read(ins_list[0])}, (uint32_t)({expr_read(ins_list[1])}));")
            elif opc == "INT_RIGHT":
                lv, ty = lval_write(out)
                bits = out.size * 8
                lines.append(f"    {lv} = ({ty})p_shr{bits}({expr_read(ins_list[0])}, (uint32_t)({expr_read(ins_list[1])}));")
            elif opc == "INT_SRIGHT":
                lv, ty = lval_write(out)
                bits = out.size * 8
                lines.append(f"    {lv} = ({ty})p_sar{bits}({expr_read(ins_list[0])}, (uint32_t)({expr_read(ins_list[1])}));")
            elif opc == "INT_CARRY":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = p_carry32({expr_read(ins_list[0])}, {expr_read(ins_list[1])});")
            elif opc == "INT_SCARRY":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = p_scarry32({expr_read(ins_list[0])}, {expr_read(ins_list[1])});")
            elif opc == "INT_SBORROW":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = p_sborrow32({expr_read(ins_list[0])}, {expr_read(ins_list[1])});")
            elif opc == "INT_ZEXT":
                lv, ty = lval_write(out)
                lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])});")
            elif opc == "INT_SEXT":
                lv, ty = lval_write(out)
                si = S_TYPES[ins_list[0].size]
                so = S_TYPES[out.size]
                lines.append(f"    {lv} = ({ty})({so})({si})({expr_read(ins_list[0])});")
            elif opc == "SUBPIECE":
                lv, ty = lval_write(out)
                sh = ins_list[1].offset * 8
                if sh == 0:
                    lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])});")
                else:
                    lines.append(f"    {lv} = ({ty})({expr_read(ins_list[0])} >> {sh});")
            elif opc == "BOOL_NEGATE":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)((!({expr_read(ins_list[0])} & 1u)) ? 1u : 0u);")
            elif opc == "BOOL_AND":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)(({expr_read(ins_list[0])} & {expr_read(ins_list[1])}) & 1u);")
            elif opc == "BOOL_OR":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)(({expr_read(ins_list[0])} | {expr_read(ins_list[1])}) & 1u);")
            elif opc == "BOOL_XOR":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = (uint8_t)(({expr_read(ins_list[0])} ^ {expr_read(ins_list[1])}) & 1u);")
            elif opc == "FLOAT_NAN":
                lv, _ = lval_write(out)
                fn_n = "p_f32_nan" if ins_list[0].size == 4 else "p_f64_nan"
                lines.append(f"    {lv} = {fn_n}({expr_read(ins_list[0])});")
            elif opc in ("FLOAT_EQUAL", "FLOAT_LESS", "FLOAT_LESSEQUAL"):
                lv, _ = lval_write(out)
                cvt = "u32_to_f32" if ins_list[0].size == 4 else "u64_to_f64"
                cop = {"FLOAT_EQUAL": "==", "FLOAT_LESS": "<", "FLOAT_LESSEQUAL": "<="}[opc]
                lines.append(f"    {lv} = (uint8_t)({cvt}({expr_read(ins_list[0])}) {cop} {cvt}({expr_read(ins_list[1])}));")
            elif opc in ("FLOAT_ADD", "FLOAT_SUB", "FLOAT_MULT", "FLOAT_DIV"):
                lv, _ = lval_write(out)
                fop = {"FLOAT_ADD": "+", "FLOAT_SUB": "-", "FLOAT_MULT": "*", "FLOAT_DIV": "/"}[opc]
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32(u32_to_f32({expr_read(ins_list[0])}) {fop} u32_to_f32({expr_read(ins_list[1])}));")
                else:
                    lines.append(f"    {lv} = f64_to_u64(u64_to_f64({expr_read(ins_list[0])}) {fop} u64_to_f64({expr_read(ins_list[1])}));")
            elif opc == "FLOAT_NEG":
                lv, _ = lval_write(out)
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32(-u32_to_f32({expr_read(ins_list[0])}));")
                else:
                    lines.append(f"    {lv} = f64_to_u64(-u64_to_f64({expr_read(ins_list[0])}));")
            elif opc == "FLOAT_ABS":
                lv, _ = lval_write(out)
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32(fabsf(u32_to_f32({expr_read(ins_list[0])})));")
                else:
                    lines.append(f"    {lv} = f64_to_u64(fabs(u64_to_f64({expr_read(ins_list[0])})));")
            elif opc == "FLOAT_SQRT":
                lv, _ = lval_write(out)
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32(sqrtf(u32_to_f32({expr_read(ins_list[0])})));")
                else:
                    lines.append(f"    {lv} = f64_to_u64(sqrt(u64_to_f64({expr_read(ins_list[0])})));")
            elif opc == "FLOAT2FLOAT":
                lv, _ = lval_write(out)
                if out.size == 4 and ins_list[0].size == 8:
                    lines.append(f"    {lv} = f32_to_u32((float)u64_to_f64({expr_read(ins_list[0])}));")
                elif out.size == 8 and ins_list[0].size == 4:
                    lines.append(f"    {lv} = f64_to_u64((double)u32_to_f32({expr_read(ins_list[0])}));")
                else:
                    raise ValueError(f"Unexpected FLOAT2FLOAT sizes {out.size} <- {ins_list[0].size}")
            elif opc == "TRUNC":
                lv, ty = lval_write(out)
                is_u = ".u32" in ins.asm
                if ins_list[0].size == 8:
                    if is_u:
                        lines.append(f"    {lv} = ({ty})f64_to_u32_sat(u64_to_f64({expr_read(ins_list[0])}));")
                    else:
                        lines.append(f"    {lv} = ({ty})(int64_t)(int32_t)f64_to_s32_sat(u64_to_f64({expr_read(ins_list[0])}));")
                else:
                    if is_u:
                        lines.append(f"    {lv} = ({ty})f32_to_u32_sat(u32_to_f32({expr_read(ins_list[0])}));")
                    else:
                        lines.append(f"    {lv} = ({ty})f32_to_s32_sat(u32_to_f32({expr_read(ins_list[0])}));")
            elif opc == "BRANCH":
                dst = ins_list[0]
                if dst.space == "ram":
                    lines.append(f"    {_branch_stmt(dst.offset, fn_vas, idx)}")
                elif dst.space == "c":
                    d_off = dst.offset if dst.offset < 0x80000000 else dst.offset - 0x100000000
                    lines.append(f"    goto L_{ins.va:08x}_{op.seq + d_off};")
                else:
                    raise ValueError(f"Unsupported BRANCH target {dst}")
            elif opc == "CBRANCH":
                cond = expr_read(ins_list[1])
                dst = ins_list[0]
                if dst.space == "ram":
                    lines.append(f"    if (({cond}) & 1u) {{ {_branch_stmt(dst.offset, fn_vas, idx)} }}")
                elif dst.space == "c":
                    d_off = dst.offset if dst.offset < 0x80000000 else dst.offset - 0x100000000
                    lines.append(f"    if (({cond}) & 1u) goto L_{ins.va:08x}_{op.seq + d_off};")
                else:
                    raise ValueError(f"Unsupported CBRANCH target {dst}")
            elif opc == "BRANCHIND":
                t_expr = expr_read(ins_list[0])
                targets = idx.switches.get(ins.va)
                if targets:
                    lines.append(f"    switch ((uint32_t)({t_expr})) {{")
                    for t in targets:
                        if t in fn_vas:
                            lines.append(f"        case 0x{t:08x}u: goto L_{t:08x};")
                        elif t in idx.fn_entries:
                            lines.append(f"        case 0x{t:08x}u: call_target(c, mem, 0x{t:08x}u); return;")
                        else:
                            lines.append(f"        case 0x{t:08x}u: call_indirect(c, mem, 0x{t:08x}u); return;")
                    lines.append(f"        default: call_indirect(c, mem, (uint32_t)({t_expr})); return;")
                    lines.append("    }")
                else:
                    lines.append(f"    call_indirect(c, mem, (uint32_t)({t_expr})); return;")
            elif opc == "CALL":
                dst = ins_list[0].offset
                if dst in idx.external_stubs:
                    lines.append(f"    call_import(c, mem, 0x{dst:08x}u);")
                elif dst in idx.weak_internal:
                    lines.append(f"    call_target(c, mem, 0x{idx.weak_internal[dst]:08x}u);")
                else:
                    lines.append(f"    call_target(c, mem, 0x{dst:08x}u);")
            elif opc == "CALLIND":
                lines.append(f"    call_indirect(c, mem, (uint32_t)({expr_read(ins_list[0])}));")
            elif opc == "RETURN":
                lines.append("    return;")
            elif opc == "CALLOTHER:setISAMode":
                pass
            elif opc == "CALLOTHER:DataMemoryBarrier" or opc == "CALLOTHER:coproc_moveto_Data_Memory_Barrier":
                lines.append("    __atomic_thread_fence(__ATOMIC_SEQ_CST);")
            elif opc == "CALLOTHER:hasExclusiveAccess":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = 1u;")
            elif opc == "CALLOTHER:FloatVectorAdd":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_add({expr_read(ins_list[1])}, {expr_read(ins_list[2])});")
            elif opc == "CALLOTHER:FloatVectorSub":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_sub({expr_read(ins_list[1])}, {expr_read(ins_list[2])});")
            elif opc == "CALLOTHER:FloatVectorMult":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_mul({expr_read(ins_list[1])}, {expr_read(ins_list[2])});")
            elif opc == "CALLOTHER:FloatVectorMax":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_max({expr_read(ins_list[1])}, {expr_read(ins_list[2])});")
            elif opc == "CALLOTHER:FloatVectorMin":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_min({expr_read(ins_list[1])}, {expr_read(ins_list[2])});")
            elif opc == "CALLOTHER:FloatVectorNeg":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_neg({expr_read(ins_list[1])});")
            elif opc == "CALLOTHER:FloatVectorAbsolute":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = vec_f32_abs({expr_read(ins_list[1])});")
            elif opc == "CALLOTHER:FPToFixed":
                lv, _ = lval_write(out)
                fbits = ins_list[2].offset
                is_u = 1 if ins_list[3].offset != 0 else 0
                lines.append(f"    {lv} = vec_fp_to_fixed({expr_read(ins_list[1])}, {fbits}, {is_u});")
            elif opc == "CALLOTHER:FixedToFP":
                lv, _ = lval_write(out)
                fbits = ins_list[2].offset
                is_u = 1 if ins_list[3].offset != 0 else 0
                lines.append(f"    {lv} = vec_fixed_to_fp({expr_read(ins_list[1])}, {fbits}, {is_u});")
            elif opc == "CALLOTHER:VectorSignedToFloat":
                lv, _ = lval_write(out)
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32((float)(int32_t)({expr_read(ins_list[1])}));")
                else:
                    lines.append(f"    {lv} = f64_to_u64((double)(int32_t)({expr_read(ins_list[1])}));")
            elif opc == "CALLOTHER:VectorUnsignedToFloat":
                lv, _ = lval_write(out)
                if out.size == 4:
                    lines.append(f"    {lv} = f32_to_u32((float)(uint32_t)({expr_read(ins_list[1])}));")
                else:
                    lines.append(f"    {lv} = f64_to_u64((double)(uint32_t)({expr_read(ins_list[1])}));")
            elif opc == "CALLOTHER:software_udf":
                lv, _ = lval_write(out)
                lines.append(f"    {lv} = 0u; __builtin_trap();")
            else:
                raise ValueError(f"Unhandled P-code op {opc} at 0x{ins.va:08x}")

        if (ins.va, len(ins.ops)) in needed_intra_labels:
            lines.append(f"L_{ins.va:08x}_{len(ins.ops)}:;")

        # Handle non-contiguous fallthrough cleanly (especially across cloned tail blocks or literal-pool gaps)
        last_op = ins.ops[-1].op if ins.ops else ""
        if last_op not in ("BRANCH", "RETURN", "BRANCHIND"):
            ft_va = ins.va + ins.length
            next_va = insns[i + 1].va if i + 1 < len(insns) else None
            if next_va != ft_va:
                if ft_va in fn_vas:
                    lines.append(f"    goto L_{ft_va:08x};")
                elif ft_va in idx.fn_entries:
                    lines.append(f"    call_target(c, mem, 0x{ft_va:08x}u); return;")
                else:
                    # Tail trap or dead instruction after abort
                    lines.append("    return;")

    lines.append("}")
    return "\n".join(lines)
