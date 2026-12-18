# 00 — Non-Negotiable Rules

1. **R1 — Pure Static Recompilation (No Emulation / No Interpreter):**
   Every executable ARM/Thumb instruction in the armv7 slice of `Payload/Asphalt6.app/Asphalt6` is lifted from Ghidra P-code to C11 and compiled directly to native Windows x86-64 machine code. No QEMU, Unicorn, Dynarmic, or ARM interpreter is shipped in the runtime.
2. **R2 — Original Game Assets Only (Unmodified IPA):**
   Never modify, decrypt on disk, re-pack, or strip `Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa` or its extracted `Payload/Asphalt6.app/` files. The derived armv7 slice (`analysis/work/asphalt6_armv7.macho`) is a read-only copy of the fat binary's second slice. Runtime VFS reads untouched `analysis/ipa_extract/` assets and redirects all writes to `build/userdata/` in development builds. The standalone end-user installer copies the `Payload/Asphalt6.app/` files bit-identically from the user's unmodified v1.1.6 IPA into `<InstallDir>\Payload\Asphalt6.app\` (the IPA itself is only read), and the installed game redirects all runtime writes to `<InstallDir>\userdata\`.
3. **R3 — Zero Speculation / Evidence Discipline:**
   Every technical claim about the binary, dyld tables, ObjC selectors, GL calls, or resource layout must resolve to an REA `ev_*` evidence record or a reproducible script output recorded in `docs/06-EVIDENCE.md`.
4. **R4 — Coverage-First Pipeline:**
   Before compiling, measure `__TEXT.__text` coverage, 100% P-code opcode / `CALLOTHER` userop coverage, and 100% dyld import / weak bind / ObjC metadata resolution.
5. **R5 — Live Documentation Hygiene:**
   Update `docs/05-STATE.md` and `docs/06-EVIDENCE.md` at the end of every milestone.
6. **R6 — Clean Separation of Reference & Target:** Reuse the proven iOS static-recompilation pipeline (Ghidra scripts, lifter, runtime skeleton) cleanly; do not copy game-specific data from unrelated reference workspaces or overwrite them. All host-side code, recompiler tooling, installer code, and documentation in this repository are MIT licensed.
   Use `Asphalt6HD-iOS` only as the proven iOS static-recompilation pipeline reference (Ghidra scripts/lifter/runtime skeleton); do not copy game-specific data or overwrite its workspace.
