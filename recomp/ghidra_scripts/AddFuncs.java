//@category Asphalt6
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.lang.*;
import java.math.BigInteger;

public class AddFuncs extends GhidraScript {
    @Override
    public void run() throws Exception {
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        ghidra.program.model.lang.Register tmode = currentProgram.getRegister("TMode");
        RegisterValue t0 = new RegisterValue(tmode, BigInteger.ZERO);
        for (String arg : getScriptArgs()) {
            long va = Long.parseLong(arg.replace("0x", ""), 16) & ~1L;
            Address a = space.getAddress(va);
            if (listing.getInstructionAt(a) == null) {
                listing.clearCodeUnits(a, space.getAddress(va + 3), false);
                currentProgram.getProgramContext().setRegisterValue(a, a, t0);
                disassemble(a);
            }
            Function f = fm.getFunctionAt(a);
            if (f == null) {
                f = createFunction(a, null);
            }
            if (f != null) {
                println("AddFuncs: function " + f.getName() + " @ 0x" + Long.toHexString(va) + " body=" + f.getBody().getNumAddresses());
            } else {
                println("AddFuncs: FAILED @ 0x" + Long.toHexString(va));
            }
        }
    }
}
