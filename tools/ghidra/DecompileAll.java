// DecompileAll.java OUTDIR — run by tools/ghidra.sh decompile. Writes the
// decompiler's C for every function to OUTDIR/<addr >> 16>.c in address
// order, each under a `// addr name` line, and OUTDIR/index.tsv (addr,
// file:line, bytes, name, notes). A prologue-entry thunk has no body of its
// own: its address is on its function's `//` line and has an index row that
// points there.
import java.io.File;
import java.io.PrintWriter;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentSkipListMap;

import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.decompiler.parallel.DecompilerCallback;
import ghidra.app.decompiler.parallel.ParallelDecompiler;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.util.task.TaskMonitor;

public class DecompileAll extends GhidraScript {
	static final int TIMEOUT = 120;	// seconds per function

	@Override
	public void run() throws Exception {
		File out = new File(getScriptArgs()[0]);
		out.mkdirs();
		for (File f : out.listFiles((d, n) -> n.endsWith(".c")))
			f.delete();

		List<Function> funcs = new ArrayList<>();
		Map<Long, List<Long>> thunks = new HashMap<>();
		for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
			if (!f.isThunk())
				funcs.add(f);
			else
				thunks.computeIfAbsent(f.getThunkedFunction(true).getEntryPoint().getOffset(),
					k -> new ArrayList<>()).add(f.getEntryPoint().getOffset());
		}

		DecompilerCallback<Object[]> cb = new DecompilerCallback<>(currentProgram, d -> {
			DecompileOptions o = new DecompileOptions();
			o.grabFromProgram(currentProgram);
			d.setOptions(o);
			d.toggleCCode(true);
			d.toggleSyntaxTree(false);
			d.setSimplificationStyle("decompile");
		}) {
			@Override
			public Object[] process(DecompileResults r, TaskMonitor m) {
				String c = r.decompileCompleted() ? r.getDecompiledFunction().getC() : null;
				String err = c != null ? "" : r.isTimedOut() ? "timeout" : r.getErrorMessage().trim();
				return new Object[] { r.getFunction(), c, err };
			}
		};
		cb.setTimeout(TIMEOUT);
		Map<Long, Object[]> done = new ConcurrentSkipListMap<>();
		ParallelDecompiler.decompileFunctions(cb, currentProgram, funcs.iterator(),
			r -> done.put(((Function) r[0]).getEntryPoint().getOffset(), r), monitor);
		cb.dispose();

		int failed = 0, flagged = 0;
		long lines = 0, chunk = -1;
		int line = 0;
		PrintWriter w = null;
		try (PrintWriter idx = new PrintWriter(new File(out, "index.tsv"))) {
			for (Map.Entry<Long, Object[]> e : done.entrySet()) {
				long a = e.getKey();
				Function f = (Function) e.getValue()[0];
				String c = (String) e.getValue()[1];
				String note = (String) e.getValue()[2];
				if (a >>> 16 != chunk) {
					if (w != null)
						w.close();
					chunk = a >>> 16;
					w = new PrintWriter(new File(out, String.format("%04x.c", chunk)));
					line = 0;
				}
				if (c == null) {
					failed++;
					c = "\n/* not decompiled: " + note.replace("*/", "* /") + " */\n";
					note = "failed: " + note.replace('\n', ' ').replace('\t', ' ');
				}
				else {
					// what to distrust: stack arguments at the wrong offset
					// (call f,[regs],imm), code the decompiler gave up on
					if (c.contains("in_stack"))
						note += "stack ";
					if (c.contains("halt_baddata"))
						note += "baddata ";
					if (c.contains("Could not recover jumptable"))
						note += "jumptable ";
					if (c.contains("unaff_"))
						note += "unaff ";
					note = note.trim();
					if (!note.isEmpty())
						flagged++;
				}
				String head = String.format("// %08x %s", a, f.getName());
				for (long t : thunks.getOrDefault(a, List.of())) {
					head += String.format(" (entry %08x)", t);
					idx.printf("%08x\t%04x.c:%d\t0\t%s\tthunk\n", t, chunk, line + 1, f.getName());
				}
				String text = head + c.stripTrailing() + "\n\n";
				idx.printf("%08x\t%04x.c:%d\t%d\t%s\t%s\n", a, chunk, line + 1,
					f.getBody().getNumAddresses(), f.getName(), note);
				w.print(text);
				int n = (int) text.chars().filter(ch -> ch == '\n').count();
				line += n;
				lines += n;
			}
		}
		if (w != null)
			w.close();
		println(String.format("%d functions, %d lines, %d flagged, %d failed, %d missing -> %s",
			done.size(), lines, flagged, failed, funcs.size() - done.size(), out));
	}
}
