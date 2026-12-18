//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class DecompileOne extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            throw new IllegalArgumentException("Usage: DecompileOne <out.txt> <addr> [addr...]");
        }
        String outPath = args[0];
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface ifc = new DecompInterface();
        ifc.toggleCCode(true);
        ifc.toggleSyntaxTree(true);
        ifc.openProgram(currentProgram);
        StringBuilder sb = new StringBuilder();
        for (int i = 1; i < args.length; i++) {
            long va = Long.parseLong(args[i].replace("0x", ""), 16) & ~1L;
            Address a = space.getAddress(va);
            Function fn = fm.getFunctionAt(a);
            if (fn == null) fn = fm.getFunctionContaining(a);
            sb.append("\n================ 0x").append(Long.toHexString(va)).append(" ================\n");
            if (fn == null) {
                sb.append("NO FUNCTION\n");
                continue;
            }
            sb.append("Function: ").append(fn.getName()).append(" @ ").append(fn.getEntryPoint()).append("\n");
            DecompileResults res = ifc.decompileFunction(fn, 60, monitor);
            if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
                sb.append(res.getDecompiledFunction().getC()).append("\n");
            } else {
                sb.append("DECOMP FAILED: ").append(res != null ? res.getErrorMessage() : "null").append("\n");
            }
        }
        ifc.dispose();
        Files.write(Paths.get(outPath), sb.toString().getBytes(StandardCharsets.UTF_8));
        println("DecompileOne wrote " + outPath);
    }
}
