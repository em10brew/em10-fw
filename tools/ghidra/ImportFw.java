// ImportFw.java map SEEDS | names FUNCS LABELS — run by tools/ghidra.sh.
// `map` (before analysis) lays out the memory map of notes/system.md around
// block 00 and disassembles the seed addresses; `names` (after) creates the
// functions of disasm/fw.db that analysis did not reach, names them, and
// folds each function's prologue entry into the entry `call` uses.
import java.io.BufferedReader;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;

public class ImportFw extends GhidraScript {
	static final long BASE = 0x7D991020L;

	@Override
	public void run() throws Exception {
		String[] a = getScriptArgs();
		if (a[0].equals("map")) {
			map();
			seed(a[1]);
		}
		else {
			names(a[1], SourceType.ANALYSIS);
			names(a[2], SourceType.USER_DEFINED);
			stubs();
		}
	}

	private MemoryBlock ram(String name, long start, long len, boolean x, boolean io) throws Exception {
		MemoryBlock b = currentProgram.getMemory().createUninitializedBlock(name, toAddr(start), len, false);
		b.setPermissions(true, true, x);
		b.setVolatile(io);
		return b;
	}

	private void map() throws Exception {
		Memory mem = currentProgram.getMemory();
		MemoryBlock code = mem.getBlock(toAddr(BASE));
		code.setName("block00");
		code.setPermissions(true, false, true);
		ram("cpureg", 0x8000L, 0x100, false, true);
		ram("onchip", 0x47000000L, 0x1000, false, false);
		ram("dram", 0x60000000L, 0x10000000L, false, false);
		ram("scratch", 0x8FF00000L, 0x400, false, false);
		ram("io", 0x98000000L, 0x05000000L, false, true);
		ram("dram_uncached", 0xA0000000L, 0x10000000L, false, false);
		// boot copies the memcpy/memset helpers at 0x47001000 out of block 00
		byte[] helpers = new byte[0x1000];
		mem.getBytes(toAddr(0x7E9DA800L), helpers);
		MemoryBlock oc = mem.createInitializedBlock("onchip_code", toAddr(0x47001000L), 0x1000, (byte) 0, monitor, false);
		mem.setBytes(oc.getStart(), helpers);
		oc.setPermissions(true, false, true);
		// both conventions are in the cspec, and the analyzer that picks
		// between them would hand firmware functions to GCC's
		setAnalysisOption(currentProgram, "Call Convention ID", "false");
		addEntryPoint(toAddr(BASE));
		createLabel(toAddr(BASE), "reset", true, SourceType.USER_DEFINED);
	}

	private void seed(String file) throws Exception {
		int n = 0;
		try (BufferedReader r = new BufferedReader(new FileReader(file))) {
			for (String l; (l = r.readLine()) != null;) {
				Address at = toAddr(Long.parseLong(l.trim(), 16));
				if (getInstructionAt(at) == null && !disassemble(at)) {
					continue;
				}
				if (getFunctionAt(at) == null) {
					createFunction(at, null);
				}
				n++;
			}
		}
		println("seeded " + n + " functions");
	}

	private void names(String file, SourceType src) throws Exception {
		int made = 0, named = 0, missing = 0;
		try (BufferedReader r = new BufferedReader(new FileReader(file))) {
			for (String l; (l = r.readLine()) != null;) {
				String[] f = l.split("\t");
				Address at = toAddr(Long.parseLong(f[0], 16));
				String name = f.length > 1 && !f[1].isBlank() ? f[1].trim() : null;
				Function fn = getFunctionAt(at);
				// only where analysis already has code: fw.db's call targets
				// include calls decoded out of data
				if (fn == null && getInstructionAt(at) != null && getFunctionContaining(at) == null) {
					fn = createFunction(at, null);
					if (fn != null) {
						made++;
					}
				}
				if (fn == null) {
					missing++;
					if (name != null && src == SourceType.USER_DEFINED) {
						createLabel(at, name, true, src);
					}
					continue;
				}
				if (name != null) {
					try {
						fn.setName(name, src);
					}
					catch (Exception e) {
						fn.setName(name.replaceAll("[^A-Za-z0-9_]", "_"), src);
					}
					named++;
				}
			}
		}
		println(file + ": " + made + " functions created, " + named + " named, " + missing + " not code in Ghidra");
	}

	// movm [regs],(sp) and add -n,sp: the frame a `calls` or a pointer call
	// leaves to the callee and a `call f+k,[regs],n` builds itself
	private boolean prologue(Instruction in) throws Exception {
		int b0 = in.getByte(0) & 0xff;
		if (b0 == 0xcf) {
			return true;
		}
		return (b0 == 0xf8 || b0 == 0xfa || b0 == 0xfc) && (in.getByte(1) & 0xff) == 0xfe;
	}

	// A function has two entries: its prologue, and the instruction after it
	// that `call` targets. Analysis makes a function of each; the prologue
	// becomes a thunk of the other so both carry one name and one body.
	private void stubs() throws Exception {
		List<Function> all = new ArrayList<>();
		currentProgram.getFunctionManager().getFunctions(true).forEach(all::add);
		int n = 0;
		for (Function f : all) {
			Address at = f.getEntryPoint();
			Instruction in = getInstructionAt(at);
			while (in != null && prologue(in) && at.subtract(f.getEntryPoint()) < 12) {
				at = in.getMaxAddress().next();
				in = getInstructionAt(at);
			}
			Function body = getFunctionAt(at);
			if (body == null || body == f || body.isThunk()) {
				continue;
			}
			SourceType fs = f.getSymbol().getSource(), bs = body.getSymbol().getSource();
			if (fs != SourceType.DEFAULT) {
				if (bs == SourceType.DEFAULT || (fs == SourceType.USER_DEFINED && bs != SourceType.USER_DEFINED)) {
					body.setName(f.getName(), fs);
				}
				f.setName(null, SourceType.DEFAULT);
			}
			f.setThunkedFunction(body);
			n++;
		}
		println(n + " prologue entries made thunks");
	}
}
