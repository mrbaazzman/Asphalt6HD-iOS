//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import java.io.*;
import java.math.BigInteger;
import java.nio.file.*;
import java.util.*;

public class CensusText extends GhidraScript {
    private static final long TEXT_START = 0x00002440L;
    private static final long TEXT_END   = 0x0063d0a4L; // exclusive

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            throw new IllegalArgumentException("Usage: CensusText <entries.tsv> <out_dir>");
        }
        String entriesPath = args[0];
        String outDir = args[1];

        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        AddressFactory af = currentProgram.getAddressFactory();
        AddressSpace space = af.getDefaultAddressSpace();
        ghidra.program.model.lang.Register tmodeReg = currentProgram.getRegister("TMode");

        Address startAddr = space.getAddress(TEXT_START);
        Address endAddr = space.getAddress(TEXT_END - 1);
        AddressSet textSet = new AddressSet(startAddr, endAddr);

        long instrBytes = 0;
        long instrCount = 0;
        long armInstrCount = 0;
        long thumbInstrCount = 0;
        long dataBytes = 0;
        long undefBytes = 0;
        long instrInFuncBytes = 0;
        long instrOrphanBytes = 0;
        long instrOrphanCount = 0;
        Map<String, long[]> mnemCounts = new TreeMap<>();
        List<long[]> orphanRuns = new ArrayList<>();
        List<long[]> undefRuns = new ArrayList<>();

        InstructionIterator iit = listing.getInstructions(textSet, true);
        long prevEnd = TEXT_START;
        while (iit.hasNext()) {
            Instruction ins = iit.next();
            long a = ins.getAddress().getOffset();
            int len = ins.getLength();
            if (a + len > TEXT_END) {
                continue;
            }
            if (a > prevEnd) {
                // Gap [prevEnd, a) contains data or undefined
            }
            prevEnd = Math.max(prevEnd, a + len);
            instrCount++;
            instrBytes += len;

            boolean isThumb = false;
            if (tmodeReg != null) {
                BigInteger tv = currentProgram.getProgramContext().getValue(tmodeReg, ins.getAddress(), false);
                if (tv != null && tv.intValue() != 0) isThumb = true;
            }
            if (isThumb) thumbInstrCount++;
            else armInstrCount++;

            String mnem = ins.getMnemonicString();
            long[] st = mnemCounts.computeIfAbsent(mnem, k -> new long[2]);
            st[0]++;
            st[1] += len;

            Function fn = fm.getFunctionContaining(ins.getAddress());
            if (fn != null) {
                instrInFuncBytes += len;
            } else {
                instrOrphanBytes += len;
                instrOrphanCount++;
                if (orphanRuns.isEmpty() || orphanRuns.get(orphanRuns.size() - 1)[1] != a) {
                    orphanRuns.add(new long[]{a, a + len, 1});
                } else {
                    long[] r = orphanRuns.get(orphanRuns.size() - 1);
                    r[1] = a + len;
                    r[2]++;
                }
            }
        }

        DataIterator dit = listing.getDefinedData(textSet, true);
        while (dit.hasNext()) {
            Data d = dit.next();
            long a = d.getAddress().getOffset();
            int len = d.getLength();
            if (a < TEXT_END) {
                dataBytes += Math.min(len, (int)(TEXT_END - a));
            }
        }

        CodeUnitIterator cuit = listing.getCodeUnits(textSet, true);
        while (cuit.hasNext()) {
            CodeUnit cu = cuit.next();
            if (cu instanceof Data && !((Data) cu).isDefined()) {
                long a = cu.getAddress().getOffset();
                int len = cu.getLength();
                undefBytes += len;
                if (undefRuns.isEmpty() || undefRuns.get(undefRuns.size() - 1)[1] != a) {
                    undefRuns.add(new long[]{a, a + len});
                } else {
                    undefRuns.get(undefRuns.size() - 1)[1] = a + len;
                }
            }
        }

        int funcCount = 0;
        long funcBodyBytes = 0;
        FunctionIterator fit = fm.getFunctions(textSet, true);
        while (fit.hasNext()) {
            Function fn = fit.next();
            funcCount++;
            funcBodyBytes += fn.getBody().getNumAddresses();
        }

        // Check exports, mod_init_func, objc_imps, sjlj sites from entries.tsv
        List<String> missingResults = new ArrayList<>();
        int[] catTotal = new int[4]; // 0=export, 1=modinit, 2=objc, 3=sjlj
        int[] catMissFunc = new int[4];
        int sjljPlus4InFunc = 0, sjljPlus8InSame = 0, sjljPlus8InOther = 0, sjljPlus8Orphan = 0, sjljPlus8Undef = 0;

        for (String line : Files.readAllLines(Paths.get(entriesPath))) {
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] parts = line.split("\t", -1);
            String kind = parts[0];
            long va = Long.parseLong(parts[1], 16);
            String label = parts.length > 2 ? parts[2] : "";
            Address addr = space.getAddress(va);
            Function fnAt = fm.getFunctionAt(addr);
            Function fnCont = fm.getFunctionContaining(addr);
            if ("export".equals(kind)) {
                catTotal[0]++;
                if (fnAt == null) {
                    catMissFunc[0]++;
                    if (missingResults.size() < 200) missingResults.add("MISS_EXPORT\t" + parts[1] + "\tcont=" + (fnCont != null ? fnCont.getEntryPoint() : "NONE") + "\t" + label);
                }
            } else if ("modinit".equals(kind)) {
                catTotal[1]++;
                if (fnAt == null) {
                    catMissFunc[1]++;
                    missingResults.add("MISS_MODINIT\t" + parts[1] + "\tcont=" + (fnCont != null ? fnCont.getEntryPoint() : "NONE"));
                }
            } else if ("objc".equals(kind)) {
                catTotal[2]++;
                if (fnAt == null) {
                    catMissFunc[2]++;
                    missingResults.add("MISS_OBJC\t" + parts[1] + "\tcont=" + (fnCont != null ? fnCont.getEntryPoint() : "NONE") + "\t" + label);
                }
            } else if ("sjlj".equals(kind)) {
                catTotal[3]++;
                Address a4 = space.getAddress(va + 4);
                Address a8 = space.getAddress(va + 8);
                Function f0 = fm.getFunctionContaining(addr);
                Function f4 = fm.getFunctionContaining(a4);
                Function f8 = fm.getFunctionContaining(a8);
                if (f4 != null) sjljPlus4InFunc++;
                if (listing.getInstructionAt(a8) == null) {
                    sjljPlus8Undef++;
                } else if (f8 == null) {
                    sjljPlus8Orphan++;
                } else if (f0 != null && f8.getEntryPoint().equals(f0.getEntryPoint())) {
                    sjljPlus8InSame++;
                } else {
                    sjljPlus8InOther++;
                }
            }
        }

        // Write summary TSV
        List<String> outLines = new ArrayList<>();
        outLines.add("SUMMARY\ttext_total_bytes\t" + (TEXT_END - TEXT_START));
        outLines.add("SUMMARY\tfunc_count\t" + funcCount);
        outLines.add("SUMMARY\tfunc_body_bytes\t" + funcBodyBytes);
        outLines.add("SUMMARY\tinstr_count\t" + instrCount);
        outLines.add("SUMMARY\tarm_instr_count\t" + armInstrCount);
        outLines.add("SUMMARY\tthumb_instr_count\t" + thumbInstrCount);
        outLines.add("SUMMARY\tinstr_bytes\t" + instrBytes);
        outLines.add("SUMMARY\tinstr_in_func_bytes\t" + instrInFuncBytes);
        outLines.add("SUMMARY\tinstr_orphan_bytes\t" + instrOrphanBytes);
        outLines.add("SUMMARY\tinstr_orphan_count\t" + instrOrphanCount);
        outLines.add("SUMMARY\torphan_runs\t" + orphanRuns.size());
        outLines.add("SUMMARY\tdata_bytes\t" + dataBytes);
        outLines.add("SUMMARY\tundef_bytes\t" + undefBytes);
        outLines.add("SUMMARY\tundef_runs\t" + undefRuns.size());
        outLines.add("SUMMARY\texports_total\t" + catTotal[0] + "\tmiss_func\t" + catMissFunc[0]);
        outLines.add("SUMMARY\tmodinit_total\t" + catTotal[1] + "\tmiss_func\t" + catMissFunc[1]);
        outLines.add("SUMMARY\tobjc_total\t" + catTotal[2] + "\tmiss_func\t" + catMissFunc[2]);
        outLines.add("SUMMARY\tsjlj_total\t" + catTotal[3] + "\tplus4_infunc\t" + sjljPlus4InFunc +
                     "\tplus8_same\t" + sjljPlus8InSame + "\tplus8_other\t" + sjljPlus8InOther +
                     "\tplus8_orphan\t" + sjljPlus8Orphan + "\tplus8_undef\t" + sjljPlus8Undef);

        for (long[] r : orphanRuns) {
            outLines.add(String.format("ORPHAN_RUN\t0x%08x\t0x%08x\t%d\t%d", r[0], r[1], r[1] - r[0], r[2]));
        }
        undefRuns.sort((a, b) -> Long.compare(b[1] - b[0], a[1] - a[0]));
        for (int i = 0; i < Math.min(100, undefRuns.size()); i++) {
            long[] r = undefRuns.get(i);
            outLines.add(String.format("UNDEF_RUN\t0x%08x\t0x%08x\t%d", r[0], r[1], r[1] - r[0]));
        }
        outLines.addAll(missingResults);
        for (Map.Entry<String, long[]> e : mnemCounts.entrySet()) {
            outLines.add("MNEM\t" + e.getKey() + "\t" + e.getValue()[0] + "\t" + e.getValue()[1]);
        }

        Files.write(Paths.get(outDir, "instruction-census-raw.tsv"), outLines);
        println("Wrote instruction-census-raw.tsv (" + outLines.size() + " lines)");
    }
}
