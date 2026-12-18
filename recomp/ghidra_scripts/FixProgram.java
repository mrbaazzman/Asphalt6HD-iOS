//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.data.Undefined;
import ghidra.program.model.lang.Register;
import ghidra.program.model.lang.RegisterValue;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.symbol.*;
import ghidra.util.task.TaskMonitor;
import java.io.*;
import java.math.BigInteger;
import java.nio.file.*;
import java.util.*;

public class FixProgram extends GhidraScript {
    private static final long TEXT_START = 0x00002440L;
    private static final long TEXT_END   = 0x0063d0a4L;

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            throw new IllegalArgumentException("Usage: FixProgram <entries.tsv>");
        }
        String entriesPath = args[0];

        Memory mem = currentProgram.getMemory();
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager refMgr = currentProgram.getReferenceManager();
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        Register tmodeReg = currentProgram.getRegister("TMode");
        RegisterValue t0 = new RegisterValue(tmodeReg, BigInteger.ZERO);
        RegisterValue t1 = new RegisterValue(tmodeReg, BigInteger.ONE);

        List<Long> sjljAddrs = new ArrayList<>();
        List<Long> entryAddrs = new ArrayList<>();
        List<Integer> entryThumb = new ArrayList<>();

        for (String line : Files.readAllLines(Paths.get(entriesPath))) {
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] p = line.split("\t", -1);
            String kind = p[0];
            long va = Long.parseLong(p[1], 16);
            if ("sjlj".equals(kind)) {
                sjljAddrs.add(va);
            } else if ("export".equals(kind) || "modinit".equals(kind) || "objc".equals(kind)) {
                int isT = (p.length >= 4 && "T".equals(p[3])) ? 1 : 0;
                entryAddrs.add(va);
                entryThumb.add(isT);
            }
        }

        // 1. Patch all 0xe28ff000 (add pc, pc, #0) in Ghidra memory to 0xea000000 (b .+8)
        int patched = 0;
        for (long va : sjljAddrs) {
            Address a = space.getAddress(va);
            int w = mem.getInt(a);
            if (w == 0xE28FF000) {
                listing.clearCodeUnits(a, space.getAddress(va + 3), false);
                mem.setInt(a, 0xEA000000);
                patched++;
            }
        }
        println("Patched SJLJ add pc,pc,#0 -> b .+8 count: " + patched);

        // 1a. Purge any bogus unaligned / TMode=1 artifacts in strictly-ARM region [TEXT_START, 0x0053422c)
        //     and bogus TMode=0 artifacts in strictly-Thumb region [0x0053422c, TEXT_END)
        int purgedBadMode = 0;
        List<Function> initFuncs = new ArrayList<>();
        fm.getFunctions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true).forEach(initFuncs::add);
        for (Function f : initFuncs) {
            long eva = f.getEntryPoint().getOffset();
            boolean bad = false;
            if ((eva & 3) != 0) bad = true;
            else {
                BigInteger tv = currentProgram.getProgramContext().getValue(tmodeReg, f.getEntryPoint(), false);
                int t = (tv != null) ? tv.intValue() : 0;
                if (t != 0) bad = true;
            }
            if (bad) {
                AddressSet body = new AddressSet(f.getBody());
                fm.removeFunction(f.getEntryPoint());
                for (AddressRange r : body) {
                    listing.clearCodeUnits(r.getMinAddress(), r.getMaxAddress(), false);
                    currentProgram.getProgramContext().setRegisterValue(r.getMinAddress(), r.getMaxAddress(), t0);
                }
                purgedBadMode++;
            }
        }
        // Also clear any stray TMode=1 instructions inside [TEXT_START, 0x0053422c) or TMode=0 instructions in [0x0053422c, TEXT_END)
        InstructionIterator modeIt = listing.getInstructions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true);
        List<AddressRange> badInsns = new ArrayList<>();
        while (modeIt.hasNext()) {
            Instruction ins = modeIt.next();
            long a = ins.getAddress().getOffset();
            BigInteger tv = currentProgram.getProgramContext().getValue(tmodeReg, ins.getAddress(), false);
            int t = (tv != null) ? tv.intValue() : 0;
            if ((t != 0 || (a & 3) != 0)) {
                badInsns.add(new AddressRangeImpl(ins.getMinAddress(), ins.getMaxAddress()));
            }
        }
        for (AddressRange r : badInsns) {
            Function owner = fm.getFunctionContaining(r.getMinAddress());
            if (owner != null) {
                AddressSet b = new AddressSet(owner.getBody());
                b.delete(r);
                try { owner.setBody(b); } catch (Exception ignored) {}
            }
            listing.clearCodeUnits(r.getMinAddress(), r.getMaxAddress(), false);
            currentProgram.getProgramContext().setRegisterValue(r.getMinAddress(), r.getMaxAddress(), t0);
        }
        println("Purged wrong-mode functions=" + purgedBadMode + ", insns=" + badInsns.size());

        // 1b. Remove any false Ghidra functions created right on sjlj+4 or sjlj+8 unless exported/entry
        Set<Long> protectedEntries = new HashSet<>(entryAddrs);
        int removedSplit = 0;
        for (long va : sjljAddrs) {
            for (long delta : new long[]{4L, 8L}) {
                long tv = va + delta;
                if (protectedEntries.contains(tv)) continue;
                Address ta = space.getAddress(tv);
                Function sf = fm.getFunctionAt(ta);
                if (sf != null) {
                    fm.removeFunction(ta);
                    removedSplit++;
                }
            }
        }
        println("Removed false SJLJ split functions: " + removedSplit);

        // 2. Ensure every known entry is disassembled cleanly with proper TMode & has a Function
        int createdFuncs = 0;
        for (int i = 0; i < entryAddrs.size(); i++) {
            long va = entryAddrs.get(i);
            Address a = space.getAddress(va);
            boolean thumb = entryThumb.get(i) != 0;
            if (listing.getInstructionAt(a) == null) {
                listing.clearCodeUnits(a, space.getAddress(va + (thumb ? 1 : 3)), false);
                currentProgram.getProgramContext().setRegisterValue(a, a, thumb ? t1 : t0);
                disassemble(a);
            }
            if (fm.getFunctionAt(a) == null) {
                Function f = createFunction(a, null);
                if (f != null) createdFuncs++;
            }
        }
        println("Created missing entry functions: " + createdFuncs);

        // 3. Re-disassemble at patched SJLJ sites (va), SJLJ resume sites (va+4), and continuations (va+8)
        for (long va : sjljAddrs) {
            Address a0 = space.getAddress(va);
            Address a4 = space.getAddress(va + 4);
            Address a8 = space.getAddress(va + 8);
            if (listing.getInstructionAt(a0) == null) {
                currentProgram.getProgramContext().setRegisterValue(a0, a0, t0);
                disassemble(a0);
            }
            if (listing.getInstructionAt(a4) == null) {
                listing.clearCodeUnits(a4, space.getAddress(va + 7), false);
                currentProgram.getProgramContext().setRegisterValue(a4, a4, t0);
                disassemble(a4);
            }
            if (listing.getInstructionAt(a8) == null) {
                listing.clearCodeUnits(a8, space.getAddress(va + 11), false);
                currentProgram.getProgramContext().setRegisterValue(a8, a8, t0);
                disassemble(a8);
            }
        }

        // 4. Heuristic ARM switch-table recovery for:
        //    add rB, pc, #off  -> ... -> ldr rD, [rIdx, rB] -> add pc, rD, rB (or ldrls/addls)
        //    AND table offsets in __TEXT.__text immediately following `add pc, rD, rB`
        int swRecovered = 0;
        int swTargetsAdded = 0;
        for (long va = TEXT_START + 16; va < TEXT_END; va += 4) {
            int w = mem.getInt(space.getAddress(va));
            // Check ADD pc, rn, rm (cond=AL, op=4, S=0, rd=15, reg-shift imm=0)
            // Encoding: 1110 0000 1000 rnnn 1111 xxxx xxxx rmmm  (actually 0x0FE0F000 == 0x0080F000 with reg operand)
            if ((w & 0xFEF0F000) == 0xE080F000 && (w & 0x02000000) == 0) {
                int rn = (w >> 16) & 0xF;
                int rm = w & 0xF;
                if (rn == 15 || rm == 15) continue;
                // Search backwards up to 16 instrs for `add rB, pc, #imm` (`0xe28fB...`)
                long tableBase = -1;
                for (int back = 1; back <= 12; back++) {
                    int pw = mem.getInt(space.getAddress(va - back * 4L));
                    if ((pw & 0xFFF00000) == 0xE2800000 && ((pw >> 16) & 0xF) == 15) {
                        int rdB = (pw >> 12) & 0xF;
                        if (rdB == rn || rdB == rm) {
                            int imm8 = pw & 0xFF;
                            int rot = ((pw >> 8) & 0xF) * 2;
                            int imm = Integer.rotateRight(imm8, rot);
                            long targetBase = (va - back * 4L) + 8L + imm;
                            if (targetBase == va + 4L) {
                                tableBase = targetBase;
                                break;
                            }
                        }
                    }
                }
                if (tableBase != va + 4L) continue;

                // Determine case count via preceding CMP rX, #imm or MOVW+CMP rX, rTmp within 20 instructions
                int maxIdx = -1;
                for (int back = 1; back <= 20; back++) {
                    int cw = mem.getInt(space.getAddress(va - back * 4L));
                    // 1) CMP rX, #imm -> 0xe35X0...
                    if ((cw & 0xFFF0F000) == 0xE3500000) {
                        int imm8 = cw & 0xFF;
                        int rot = ((cw >> 8) & 0xF) * 2;
                        int cmpVal = Integer.rotateRight(imm8, rot);
                        for (int fwd = 1; fwd <= 4 && (back - fwd) >= 1; fwd++) {
                            int nw = mem.getInt(space.getAddress(va - (back - fwd) * 4L));
                            int cond = (nw >>> 28) & 0xF;
                            if (cond == 8 || cond == 9) { // HI or LS
                                maxIdx = cmpVal;
                                break;
                            } else if (cond == 2) { // HS/CS (unsigned >= cmpVal -> branches on default)
                                maxIdx = cmpVal - 1;
                                break;
                            }
                        }
                        if (maxIdx >= 1) break;
                    }
                    // 2) CMP rIdx, rTmp -> 0xe15X000Y paired with earlier MOVW rTmp, #imm16
                    if ((cw & 0xFFF00FF0) == 0xE1500000) {
                        int rTmp = cw & 0xF;
                        for (int mback = 1; mback <= 8; mback++) {
                            int mw = mem.getInt(space.getAddress(va - (back + mback) * 4L));
                            // MOVW rTmp, #imm16: cond=14, 0011 0000 imm4 rTmp imm12
                            if ((mw & 0xFFF0F000) == (0xE3000000 | (rTmp << 12))) {
                                int cmpVal = (((mw >> 16) & 0xF) << 12) | (mw & 0xFFF);
                                int nw = mem.getInt(space.getAddress(va - (back - 1) * 4L));
                                int cond = (nw >>> 28) & 0xF;
                                if (cond == 2) maxIdx = cmpVal - 1;
                                else maxIdx = cmpVal;
                                break;
                            }
                        }
                        if (maxIdx >= 1) break;
                    }
                }
                if (maxIdx < 1 || maxIdx > 2500) {
                    int firstOff = mem.getInt(space.getAddress(tableBase));
                    if (firstOff >= 8 && firstOff <= 4096 && (firstOff & 3) == 0) {
                        maxIdx = (firstOff / 4) - 1;
                    }
                }
                if (maxIdx < 1 || maxIdx > 2500) continue;

                // Clear table entries as DWORD data and record valid code targets
                Address switchInsn = space.getAddress(va);
                if (listing.getInstructionAt(switchInsn) == null) {
                    disassemble(switchInsn);
                }
                List<Address> targets = new ArrayList<>();
                boolean ok = true;
                for (int k = 0; k <= maxIdx; k++) {
                    long entryAddr = tableBase + k * 4L;
                    if (entryAddr + 4 > TEXT_END) { ok = false; break; }
                    int rel = mem.getInt(space.getAddress(entryAddr));
                    long t = tableBase + rel;
                    if (t < TEXT_START || t >= TEXT_END || (t & 3) != 0) {
                        ok = false; break;
                    }
                    targets.add(space.getAddress(t));
                }
                if (!ok) continue;

                swRecovered++;
                listing.clearCodeUnits(space.getAddress(tableBase), space.getAddress(tableBase + (maxIdx + 1) * 4L - 1), false);
                for (int k = 0; k <= maxIdx; k++) {
                    Address ea = space.getAddress(tableBase + k * 4L);
                    createDWord(ea);
                }
                for (Address ta : targets) {
                    refMgr.addMemoryReference(switchInsn, ta, RefType.COMPUTED_JUMP, SourceType.USER_DEFINED, 0);
                    if (listing.getInstructionAt(ta) == null) {
                        listing.clearCodeUnits(ta, space.getAddress(ta.getOffset() + 3), false);
                        currentProgram.getProgramContext().setRegisterValue(ta, ta, t0);
                        disassemble(ta);
                    }
                    swTargetsAdded++;
                }
            }
        }
        println("Recovered relative switch tables: " + swRecovered + ", total case refs/targets: " + swTargetsAdded);

        // 4a-abs. Recover absolute `ldr pc, [rIdx, rBase]` switch tables (`add rBase, pc, #imm; ldr pc, [rIdx, rBase]`)
        int absSw = 0;
        for (long va = TEXT_START + 12; va < TEXT_END; va += 4) {
            int w = mem.getInt(space.getAddress(va));
            // LDR pc, [rn, rm] -> cond=E, 0110 0111 1001? Actually bit27..25=011, U=1, L=1, Rd=15 -> 0xe79.f... (or 0xe79rn, f rm)
            if ((w & 0xFEF0F000) == 0xE690F000 || (w & 0xFEF0F000) == 0xE790F000) {
                int rn = (w >> 16) & 0xF;
                int rm = w & 0xF;
                long tableBase = -1;
                for (int back = 1; back <= 6; back++) {
                    int pw = mem.getInt(space.getAddress(va - back * 4L));
                    if ((pw & 0xFFF00000) == 0xE2800000 && ((pw >> 16) & 0xF) == 15) {
                        int rdB = (pw >> 12) & 0xF;
                        if (rdB == rn || rdB == rm) {
                            int imm = Integer.rotateRight(pw & 0xFF, ((pw >> 8) & 0xF) * 2);
                            if ((va - back * 4L) + 8L + imm == va + 4L) {
                                tableBase = va + 4L;
                                break;
                            }
                        }
                    }
                }
                if (tableBase != va + 4L) continue;
                int maxIdx = -1;
                for (int back = 1; back <= 12; back++) {
                    int cw = mem.getInt(space.getAddress(va - back * 4L));
                    if ((cw & 0xFFF0F000) == 0xE3500000) {
                        int cmpVal = Integer.rotateRight(cw & 0xFF, ((cw >> 8) & 0xF) * 2);
                        int nw = mem.getInt(space.getAddress(va - (back - 1) * 4L));
                        int cond = (nw >>> 28) & 0xF;
                        if (cond == 8 || cond == 9) { maxIdx = cmpVal; break; }
                        if (cond == 2) { maxIdx = cmpVal - 1; break; }
                    }
                }
                if (maxIdx < 1 || maxIdx > 512) continue;
                Address swInsn = space.getAddress(va);
                if (listing.getInstructionAt(swInsn) == null) disassemble(swInsn);
                List<Address> targets = new ArrayList<>();
                boolean ok = true;
                for (int k = 0; k <= maxIdx; k++) {
                    int ptr = mem.getInt(space.getAddress(tableBase + k * 4L));
                    long t = ptr & 0xFFFFFFFFL;
                    if (t < TEXT_START || t >= TEXT_END || (t & 3) != 0) { ok = false; break; }
                    targets.add(space.getAddress(t));
                }
                if (!ok) continue;
                absSw++;
                listing.clearCodeUnits(space.getAddress(tableBase), space.getAddress(tableBase + (maxIdx + 1) * 4L - 1), false);
                for (int k = 0; k <= maxIdx; k++) createDWord(space.getAddress(tableBase + k * 4L));
                for (Address ta : targets) {
                    refMgr.addMemoryReference(swInsn, ta, RefType.COMPUTED_JUMP, SourceType.USER_DEFINED, 0);
                    if (listing.getInstructionAt(ta) == null) {
                        listing.clearCodeUnits(ta, space.getAddress(ta.getOffset() + 3), false);
                        disassemble(ta);
                    }
                }
            }
        }
        println("Recovered absolute ldr pc switch tables: " + absSw);

        // 4b. Promote vtable / function-pointer orphan code blocks referenced from __DATA.__const / __DATA.__data
        int dataFuncs = 0;
        for (ghidra.program.model.mem.MemoryBlock blk : mem.getBlocks()) {
            String bname = blk.getName();
            if (!blk.isInitialized()) continue;
            if (!"__const".equals(bname) && !"__data".equals(bname)) continue;
            if (blk.getStart().getOffset() < 0x00694000L) continue;
            long bs = blk.getStart().getOffset();
            long be = blk.getEnd().getOffset();
            for (long dv = bs; dv + 3 <= be; dv += 4) {
                int ptr = mem.getInt(space.getAddress(dv));
                long target = ptr & 0xFFFFFFFEL;
                boolean isThumb = (ptr & 1) != 0;
                if (target < TEXT_START || target >= TEXT_END) continue;
                if (!isThumb && (target & 3) != 0) continue;
                if (isThumb && target < TEXT_END) continue;
                Address ta = space.getAddress(target);
                if (fm.getFunctionContaining(ta) != null) continue;
                Instruction existing = listing.getInstructionAt(ta);
                if (existing == null && "__const".equals(bname)) {
                    // Check for valid ARM prologue or vtable thunk before disassembling
                    int w0 = mem.getInt(ta);
                    boolean looksPrologue = !isThumb && (
                        (w0 & 0xFFFF0000) == 0xE92D0000 ||
                        w0 == 0xE12FFF1E ||
                        (w0 & 0xFFF00FFF) == 0xE59F0000 ||
                        (w0 & 0xFF000000) == 0xEA000000
                    );
                    if (looksPrologue && listing.getDefinedDataAt(ta) == null) {
                        currentProgram.getProgramContext().setRegisterValue(ta, ta, t0);
                        disassemble(ta);
                        existing = listing.getInstructionAt(ta);
                    }
                }
                if (existing != null && fm.getFunctionContaining(ta) == null) {
                    Function nf = createFunction(ta, null);
                    if (nf != null) dataFuncs++;
                }
            }
        }
        println("Created functions from __DATA orphan pointers: " + dataFuncs);

        // 4c. Ensure every direct call target (`RefType.isCall`) inside __TEXT.__text is disassembled & is a Function
        int callFuncs = 0;
        InstructionIterator allIns = listing.getInstructions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true);
        List<Address> callTargets = new ArrayList<>();
        while (allIns.hasNext()) {
            Instruction ins = allIns.next();
            if (ins.getFlowType().isCall()) {
                for (Reference r : ins.getReferencesFrom()) {
                    if (r.getReferenceType().isCall()) {
                        Address dst = r.getToAddress();
                        if (dst.getOffset() >= TEXT_START && dst.getOffset() < TEXT_END) {
                            callTargets.add(dst);
                        }
                    }
                }
            }
        }
        for (Address dst : callTargets) {
            if (listing.getInstructionAt(dst) == null && listing.getDefinedDataAt(dst) == null) {
                disassemble(dst);
            }
            if (listing.getInstructionAt(dst) != null && fm.getFunctionContaining(dst) == null) {
                if (createFunction(dst, null) != null) callFuncs++;
            }
        }
        println("Created functions from direct call targets: " + callFuncs);

        // 4d. Promote clear standalone ARM function prologues (`stmdb sp!`, `push {r7}`, `str lr,[sp,#-4]!`) at orphan starts
        int prologueFuncs = 0;
        InstructionIterator orpIt = listing.getInstructions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true);
        while (orpIt.hasNext()) {
            Instruction ins = orpIt.next();
            Address a = ins.getAddress();
            if (fm.getFunctionContaining(a) != null) continue;
            long off = a.getOffset();
            if ((off & 3) != 0 || off >= TEXT_END) continue;
            int w = mem.getInt(a);
            if ((w & 0xFFFF0000) == 0xE92D0000 || w == 0xE52D7004 || w == 0xE52DE004) {
                if (createFunction(a, null) != null) prologueFuncs++;
            }
        }
        println("Created functions from orphan ARM prologues: " + prologueFuncs);

        // 4e. Merge bogus internal split functions (FUN_* that are only reached by non-call jumps from another function, never called/exported)
        Set<Long> dataTargets = new HashSet<>(protectedEntries);
        for (ghidra.program.model.mem.MemoryBlock blk : mem.getBlocks()) {
            if (!blk.isInitialized() || (!"__const".equals(blk.getName()) && !"__data".equals(blk.getName()))) continue;
            if (blk.getStart().getOffset() < 0x00694000L) continue;
            for (long dv = blk.getStart().getOffset(); dv + 3 <= blk.getEnd().getOffset(); dv += 4) {
                long t = mem.getInt(space.getAddress(dv)) & 0xFFFFFFFEL;
                if (t >= TEXT_START && t < TEXT_END) dataTargets.add(t);
            }
        }
        for (int pass = 0; pass < 2; pass++) {
            int mergedSplits = 0;
            List<Function> fList = new ArrayList<>();
            fm.getFunctions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true).forEach(fList::add);
            for (Function f : fList) {
                Address ep = f.getEntryPoint();
                long eva = ep.getOffset();
                if (dataTargets.contains(eva) || !f.getName().startsWith("FUN_")) continue;
                boolean hasCall = false;
                boolean hasCrossJump = false;
                ReferenceIterator rit = refMgr.getReferencesTo(ep);
                while (rit.hasNext()) {
                    Reference r = rit.next();
                    if (r.getReferenceType().isCall() || r.isEntryPointReference()) { hasCall = true; break; }
                    if (r.getReferenceType().isJump()) {
                        Function src = fm.getFunctionContaining(r.getFromAddress());
                        if (src == null || !src.getEntryPoint().equals(ep)) hasCrossJump = true;
                    }
                }
                // Also delete if another function has a jump into the interior of `f`!
                if (!hasCall && !hasCrossJump) {
                    InstructionIterator fi = listing.getInstructions(f.getBody(), true);
                    while (fi.hasNext()) {
                        Address ia = fi.next().getAddress();
                        ReferenceIterator r2 = refMgr.getReferencesTo(ia);
                        while (r2.hasNext()) {
                            Reference rr = r2.next();
                            if (rr.getReferenceType().isJump() && !rr.getReferenceType().isCall()) {
                                Function src = fm.getFunctionContaining(rr.getFromAddress());
                                if (src != null && !src.getEntryPoint().equals(ep)) {
                                    hasCrossJump = true; break;
                                }
                            }
                        }
                        if (hasCrossJump) break;
                    }
                }
                if (!hasCall && hasCrossJump) {
                    fm.removeFunction(ep);
                    mergedSplits++;
                }
            }
            println("Merged bogus split FUN_* pass " + pass + ": " + mergedSplits);
            if (mergedSplits == 0) break;
        }

        // 5. Expand all functions via BFS disassembly + CFG attachment (2 passes for fixed point)
        int expandedFuncs = 0;
        int newlyDisassembled = 0;
        int sjljPlus4Attached = 0;
        Set<Long> sjljSet = new HashSet<>(sjljAddrs);
        for (int pass = 0; pass < 2; pass++) {
            List<Function> allFuncs = new ArrayList<>();
            fm.getFunctions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true).forEach(allFuncs::add);
            for (Function fn : allFuncs) {
                if (monitor.isCancelled()) break;
                Address entry = fn.getEntryPoint();
                if (entry.getOffset() < TEXT_START || entry.getOffset() >= TEXT_END) continue;
                AddressSet before = new AddressSet(fn.getBody());
                AddressSet visited = new AddressSet(before);
                Deque<Address> q = new ArrayDeque<>();
                InstructionIterator initIt = listing.getInstructions(before, true);
                while (initIt.hasNext()) {
                    q.add(initIt.next().getAddress());
                }
                if (!before.contains(entry)) q.add(entry);
                AddressSet seen = new AddressSet();
                while (!q.isEmpty()) {
                    Address cur = q.poll();
                    if (seen.contains(cur)) continue;
                    seen.add(cur);
                    long off = cur.getOffset();
                    if (off < TEXT_START || off >= TEXT_END) continue;
                    Function owner = fm.getFunctionContaining(cur);
                    if (owner != null && !owner.getEntryPoint().equals(entry)) continue;
                    Instruction ins = listing.getInstructionAt(cur);
                    if (ins == null) {
                        Data d = listing.getDefinedDataContaining(cur);
                        if (d != null && !Undefined.isUndefined(d.getDataType())) continue;
                        if (d != null) {
                            listing.clearCodeUnits(d.getMinAddress(), d.getMaxAddress(), false);
                        }
                        disassemble(cur);
                        ins = listing.getInstructionAt(cur);
                        if (ins == null) continue;
                        newlyDisassembled++;
                    }
                    boolean clash = false;
                    for (Address a = ins.getMinAddress(); a.compareTo(ins.getMaxAddress()) <= 0; a = a.next()) {
                        Function o2 = fm.getFunctionContaining(a);
                        if (o2 != null && !o2.getEntryPoint().equals(entry)) { clash = true; break; }
                    }
                    if (clash) continue;
                    visited.addRange(ins.getMinAddress(), ins.getMaxAddress());
                    if (sjljSet.contains(off)) {
                        Address a4 = space.getAddress(off + 4L);
                        Instruction i4 = listing.getInstructionAt(a4);
                        if (i4 != null && fm.getFunctionContaining(a4) == null) {
                            visited.addRange(i4.getMinAddress(), i4.getMaxAddress());
                            sjljPlus4Attached++;
                        }
                    }
                    FlowType ft = ins.getFlowType();
                    for (Reference r : ins.getReferencesFrom()) {
                        if (r.getReferenceType().isJump() && !r.getReferenceType().isCall()) {
                            Address dst = r.getToAddress();
                            if (dst.getOffset() >= TEXT_START && dst.getOffset() < TEXT_END) {
                                q.add(dst);
                            }
                        }
                    }
                    if (ft.hasFallthrough()) {
                        Address ftAddr = ins.getFallThrough();
                        if (ftAddr != null) q.add(ftAddr);
                    }
                }
                if (visited.getNumAddresses() > before.getNumAddresses()) {
                    try {
                        fn.setBody(visited);
                        expandedFuncs++;
                    } catch (Exception ex) {
                        println("Overlap warning for " + entry + ": " + ex.getMessage());
                    }
                }
            }
        }
        println("Newly disassembled inside BFS: " + newlyDisassembled + ", expanded funcs: " + expandedFuncs + ", sjlj+4 attached: " + sjljPlus4Attached);

        // 6. Sweep genuine remaining orphan instructions into standalone functions (skip literal float/zero words)
        int orphanFuncs = 0;
        int clearedBogusOrphans = 0;
        InstructionIterator remIt = listing.getInstructions(new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1)), true);
        List<Instruction> remList = new ArrayList<>();
        while (remIt.hasNext()) remList.add(remIt.next());
        for (Instruction ins : remList) {
            Address a = ins.getAddress();
            if (fm.getFunctionContaining(a) != null) continue;
            long off = a.getOffset();
            if (off < TEXT_END && (off & 3) == 0) {
                int w = mem.getInt(a);
                // 0x00000000 (andeq), 0x3f800000 (swicc 1.0f), etc.
                if (w == 0x00000000 || (w & 0x0F000000) == 0x0F000000 || w == 0xE7FFDEFE) {
                    listing.clearCodeUnits(a, space.getAddress(off + 3), false);
                    createDWord(a);
                    clearedBogusOrphans++;
                    continue;
                }
            }
            if (createFunction(a, null) != null) {
                orphanFuncs++;
            }
        }
        println("Promoted remaining orphan blocks to functions: " + orphanFuncs + ", cleared bogus literal orphans: " + clearedBogusOrphans);
    }
}
