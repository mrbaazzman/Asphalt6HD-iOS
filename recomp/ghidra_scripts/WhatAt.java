//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;

public class WhatAt extends GhidraScript {
    @Override
    public void run() throws Exception {
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        for (String arg : getScriptArgs()) {
            long va = Long.parseLong(arg.replace("0x", ""), 16) & ~1L;
            Address a = space.getAddress(va);
            CodeUnit cu = listing.getCodeUnitContaining(a);
            Data d = listing.getDefinedDataContaining(a);
            Function f = fm.getFunctionContaining(a);
            println("WHAT 0x" + Long.toHexString(va)
                + " cu=" + (cu != null ? cu.getClass().getSimpleName() + "@0x" + Long.toHexString(cu.getAddress().getOffset()) + ":" + cu.getLength() + ":" + cu.getMnemonicString() : "null")
                + " data=" + (d != null ? d.getDataType().getName() + "@0x" + Long.toHexString(d.getAddress().getOffset()) + ":" + d.getLength() : "null")
                + " func=" + (f != null ? f.getName() + "@0x" + Long.toHexString(f.getEntryPoint().getOffset()) : "null"));
        }
    }
}
