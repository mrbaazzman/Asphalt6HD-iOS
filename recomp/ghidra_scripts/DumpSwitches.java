//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class DumpSwitches extends GhidraScript {
    private static final long TEXT_START = 0x00002440L;
    private static final long TEXT_END   = 0x0063d0a4L;

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            throw new IllegalArgumentException("Usage: DumpSwitches <out_tsv>");
        }
        String outPath = args[0];
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        AddressSet textSet = new AddressSet(space.getAddress(TEXT_START), space.getAddress(TEXT_END - 1));

        List<String> lines = new ArrayList<>();
        InstructionIterator iit = listing.getInstructions(textSet, true);
        int swCount = 0;
        while (iit.hasNext()) {
            Instruction ins = iit.next();
            if (!ins.getFlowType().isComputed()) continue;
            List<String> dsts = new ArrayList<>();
            for (Reference r : ins.getReferencesFrom()) {
                if (r.getReferenceType().isJump() && !r.getReferenceType().isCall()) {
                    long d = r.getToAddress().getOffset();
                    if (d >= TEXT_START && d < TEXT_END) {
                        dsts.add(Long.toHexString(d));
                    }
                }
            }
            if (!dsts.isEmpty()) {
                Function fn = fm.getFunctionContaining(ins.getAddress());
                String fhex = fn != null ? Long.toHexString(fn.getEntryPoint().getOffset()) : "-";
                lines.add(Long.toHexString(ins.getAddress().getOffset()) + "\t" + fhex + "\t" + ins.toString() + "\t" + String.join(" ", dsts));
                swCount++;
            }
        }
        try (BufferedWriter bw = new BufferedWriter(new OutputStreamWriter(new FileOutputStream(outPath), StandardCharsets.UTF_8))) {
            for (String ln : lines) {
                bw.write(ln);
                bw.newLine();
            }
        }
        println("DumpSwitches: " + swCount + " computed jumps with targets -> " + outPath);
    }
}
