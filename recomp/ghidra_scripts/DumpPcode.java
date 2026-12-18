//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.lang.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.pcode.*;
import java.io.*;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class DumpPcode extends GhidraScript {
    private static final long TEXT_START = 0x00002440L;
    private static final long TEXT_END   = 0x0063d0a4L;

    private String fmtVarnode(Varnode v, Language lang) {
        if (v == null) return "-";
        Address a = v.getAddress();
        String sp = a.getAddressSpace().getName();
        long off = a.getOffset();
        int sz = v.getSize();
        if ("register".equals(sp)) {
            Register r = lang.getRegister(a, sz);
            if (r != null) {
                return "reg:" + r.getName() + ":" + Long.toHexString(off) + ":" + sz;
            }
            return "reg:?:" + Long.toHexString(off) + ":" + sz;
        }
        if ("const".equals(sp)) {
            return "c:" + Long.toHexString(off) + ":" + sz;
        }
        if ("unique".equals(sp)) {
            return "u:" + Long.toHexString(off) + ":" + sz;
        }
        if ("ram".equals(sp)) {
            return "ram:" + Long.toHexString(off) + ":" + sz;
        }
        return sp + ":" + Long.toHexString(off) + ":" + sz;
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            throw new IllegalArgumentException("Usage: DumpPcode <out_tsv>");
        }
        String outPath = args[0];

        Language lang = currentProgram.getLanguage();
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        Register tmodeReg = currentProgram.getRegister("TMode");

        AddressSet textSet = new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1));

        List<Function> funcs = new ArrayList<>();
        FunctionIterator fit = fm.getFunctions(textSet, true);
        while (fit.hasNext()) {
            funcs.add(fit.next());
        }
        funcs.sort(Comparator.comparing(f -> f.getEntryPoint().getOffset()));

        int insnTotal = 0;
        int pcodeTotal = 0;

        try (BufferedWriter bw = new BufferedWriter(new OutputStreamWriter(new FileOutputStream(outPath), StandardCharsets.UTF_8), 1 << 20)) {
            // Write SLEIGH register map
            for (Register r : lang.getRegisters()) {
                if (r.getAddressSpace().getName().equals("register")) {
                    bw.write("REG\t" + r.getName() + "\t" + Long.toHexString(r.getOffset()) + "\t" + r.getMinimumByteSize() + "\t" + (r.isBaseRegister() ? "1" : "0"));
                    bw.newLine();
                }
            }
            int numUserOps = lang.getNumberOfUserDefinedOpNames();
            for (int i = 0; i < numUserOps; i++) {
                String u = lang.getUserDefinedOpName(i);
                if (u != null) {
                    bw.write("UOP\t" + i + "\t" + u);
                    bw.newLine();
                }
            }

            for (Function fn : funcs) {
                Address entry = fn.getEntryPoint();
                long eva = entry.getOffset();
                if (eva < TEXT_START || eva >= TEXT_END) continue;
                int fThumb = 0;
                if (tmodeReg != null) {
                    BigInteger tv = currentProgram.getProgramContext().getValue(tmodeReg, entry, false);
                    if (tv != null && tv.intValue() != 0) fThumb = 1;
                }
                bw.write("F\t" + Long.toHexString(eva) + "\t" + fThumb + "\t" + fn.getName());
                bw.newLine();

                InstructionIterator iit = listing.getInstructions(fn.getBody(), true);
                while (iit.hasNext()) {
                    Instruction ins = iit.next();
                    Address ia = ins.getAddress();
                    long iva = ia.getOffset();
                    if (iva < TEXT_START || iva >= TEXT_END) continue;
                    int iThumb = 0;
                    if (tmodeReg != null) {
                        BigInteger tv = currentProgram.getProgramContext().getValue(tmodeReg, ia, false);
                        if (tv != null && tv.intValue() != 0) iThumb = 1;
                    }
                    bw.write("I\t" + Long.toHexString(iva) + "\t" + ins.getLength() + "\t" + iThumb + "\t" + ins.getFlowType().toString() + "\t" + ins.toString());
                    bw.newLine();
                    insnTotal++;

                    PcodeOp[] ops = ins.getPcode(false);
                    for (int seq = 0; seq < ops.length; seq++) {
                        PcodeOp op = ops[seq];
                        String mnem = op.getMnemonic();
                        if (op.getOpcode() == PcodeOp.CALLOTHER && op.getNumInputs() > 0 && op.getInput(0).isConstant()) {
                            int uid = (int) op.getInput(0).getOffset();
                            String uname = lang.getUserDefinedOpName(uid);
                            if (uname != null) mnem = "CALLOTHER:" + uname;
                        }
                        StringBuilder sb = new StringBuilder(96);
                        sb.append("P\t").append(seq).append('\t').append(mnem).append('\t').append(fmtVarnode(op.getOutput(), lang)).append('\t');
                        int n = op.getNumInputs();
                        for (int k = 0; k < n; k++) {
                            if (k > 0) sb.append(' ');
                            sb.append(fmtVarnode(op.getInput(k), lang));
                        }
                        bw.write(sb.toString());
                        bw.newLine();
                        pcodeTotal++;
                    }
                }
            }
        }
        println("DumpPcode complete: funcs=" + funcs.size() + " insns=" + insnTotal + " pcodeOps=" + pcodeTotal + " -> " + outPath);
    }
}
