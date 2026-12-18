# 01 — Target Specification

## Input Package (Immutable)
- **IPA:** `Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa`
- **Size:** `579,774,930` bytes
- **SHA-256:** `8e8bf8ab3edd13463abe7b14ce237fe5a6e70340cba46afa167957e36d271d28`
- **Extracted Contents (`analysis/ipa_extract/`):** `5,301` regular files totaling `953,692,146` bytes
- **Bundle Metadata (`Payload/Asphalt6.app/`):**
  - `Info.plist`, `Asphalt6.plist`, `ResourceRules.plist`, `iTunesMetadata.plist`
  - `MainWindow.nib`: `15` objects, `3` connections (REA `ev_815cf84928cc6e1f3061abd3c86bbbbd17e7d8f05b7c4f9c31808f3150ec271e`)
  - `html/`: cross-promotion web gallery (`GLLive`), `GLIVE_RES/`: 37 PNG/bar files, `data/`: 862 files (`file000000.dat` map + 854 `file*.dat` + 6 `.m4v` intros)

## Target Executable (`Payload/Asphalt6.app/Asphalt6`)
- **Format:** Fat Mach-O universal (`0xcafebabe`), two ARM slices:
  - `armv6` (`cpusub 6`, offset `4096`, size `7,479,280`, SHA-256 `28026089705364ba847f4285b5757fe82d572c57a2749f34af4efc3be1f313fe`)
  - `armv7` (`cpusub 9`, offset `7,483,392`, size `7,512,208`, SHA-256 `faf2a625b17eaaa56026b0b1c3e075821e0a4b55644c0f1ffd7aef4381020f82`) — **analyzed target**
  - Fat binary size `14,995,600` B, SHA-256 `7e29d8ef12461b3633e95d9a723251ae7102a6460158e98a6c20ca3e485d9bd8`; both slices `cryptid = 0` (already decrypted by the Clutch crack, original IPA untouched).
- **armv7 Slice Layout (non-PIE fixed load address `0x1000`):**
  - `__PAGEZERO`: `0x00000000 .. 0x00001000`
  - `__TEXT`: `0x00001000 .. 0x00694000` (file `0x0 .. 0x693000`)
    - `__text`: `0x00002440 .. 0x0063d0a4`
    - `__symbol_stub4`: `0x0063d0a4 .. 0x0063e9c4` (`536` × 12-byte stubs)
    - `__stub_helper`: `0x0068da24 .. 0x0068f158`
  - `__DATA`: `0x00694000 .. 0x0074a000` (file `0x693000 .. 0x6da000` + zerofill `__common` `0x6db000+0x7300` and `__bss` `0x6e2300+0x6731c`)
    - `__mod_init_func`: `0x694014` (`417` entries), `__nl_symbol_ptr`: `0x694698` (`0x1048`), `__la_symbol_ptr`: `0x6956e0` (`0x860`)
    - `__objc_classlist`: `0x6cad48` (`39` classes), `__objc_const`: `0x6cae2c`, `__objc_selrefs`: `0x6d1f88` (`838`), `__objc_classrefs`: `0x6d2ca0` (`95`), `__objc_superrefs`: `0x6d2e1c` (`33`), `__objc_data`: `0x6d2ea0`
    - `__cfstring`: `0x6c8038` (`721` CFStrings)
  - `__LINKEDIT`: `0x0074a000 .. 0x0079b000`
- **Entry (`LC_UNIXTHREAD`):** `0x000cd214` (`start`), `_main` at `0x000d1d74`
- **Symbol & Import Scope:**
  - `LC_DYLD_INFO_ONLY`: `10,172`-equivalent export set `3,891` exports (`2,833` text exports, all ARM; `0` Thumb bit-0 exports), rebase `940` B, bind `5,555`, weak_bind `904`, lazy_bind `487`.
  - `536` `__symbol_stub4` entries: `487` lazy, `44` weak-internal, `5` bind, `0` unresolved.
  - `LC_ENCRYPTION_INFO`: `cryptoff=4096 cryptsize=6889472 cryptid=0`.
  - `LC_SYMTAB`: `nsyms=1166`; no `LC_FUNCTION_STARTS` (`ev_57a5791b9b9c7a60cdd189189a20928b0be3b43de1a578a61cc96902948c2ad9`).
  - `ObjC2`: `39` classes, `838` selrefs, `95` classrefs, `33` superrefs, `721` CFStrings.
- **Ghidra Language:** `ARM:LE:32:v8:default` (Mach-O loader default, matching REA); `0` SJLJ `add pc, pc, #0` sites.

## Resource Format (`data/file000000.dat`)
- Same Gameloft `glitch::io` obfuscation: 3-byte sliding-window key (`0x4f`) decodes map trailer `c|-|3k`; `851` virtual file mappings (`file000001.dat .. file000851.dat`).
- First 4 bytes of each `.dat` are subtracted by `(pos+1)`; content formats: `426` ZIP archives (1,868 inner files: 815 `.tga`, 483 `.bdae`, 420 `.nfo`, 65 `.txt`, 53 `.dae`, 32 `.png`, PVRTC textures/shaders), `89` raw-pixel TGA textures, `166` shader/text (`glsl/cg/hlsl`), `34` SWF (`FWS`), `45` `.bdae`, `42` `.car`, `18` XML, `12` `.track`, `9` `.traffic`.
