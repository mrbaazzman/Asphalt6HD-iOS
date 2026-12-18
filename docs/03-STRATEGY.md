# 03 — Strategy (How This Port Was Built)

This document records the end-to-end method used to create the Windows x64 native port of
Asphalt 6: Adrenaline HD (iOS v1.1.6), including the parts that are easy to forget later.

## 1. Immutable inputs and analysis copies

- The user's original IPA (`Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa`, 579,774,930 B,
  SHA-256 `8e8bf8ab3edd13463abe7b14ce237fe5a6e70340cba46afa167957e36d271d28`) stays untouched
  and is never committed.
- Extract it locally to `analysis/ipa_extract/` (5,301 files / 953,692,146 B). All game reads
  go through the VFS read-only; writes go to `userdata/`.
- Copy the fat Mach-O `Payload/Asphalt6.app/Asphalt6`; isolate the **armv7** slice to
  `analysis/work/asphalt6_armv7.macho` (`7,512,208` B, fixed non-PIE load address `0x1000`,
  entry `0x000cd214`). Fat/armv7 hashes and layout are in `docs/01-TARGET.md`.
- Run `tools/macho_census.py` and `tools/instruction_census.py` to census exports, dyld binds,
  ObjC2 metadata, stubs and instructions.

## 2. Ghidra P-code

- WSL Ghidra headless project `A6` (ARM:LE:32:v8): `FixProgram` + `AddFuncs` promote 225
  vtable/literal-pool entry points → 18,115 functions / 1,544,918 instructions.
- `recomp/ghidra_scripts/DumpPcode.java` (with `AddAndDumpFunctions.java`) emits
  `analysis/reports/pcode_all.tsv` (~390 MB, 47 opcodes, 10 userops, 0 unknown registers, 0
  missing call targets).
- `tools/dump_pcode.py` / `tools/redump_pcode.py` drive the dump from Windows/WSL.

## 3. P-code → C11 → MinGW x64

- `recomp/pcode.py` loads the TSV; `recomp/emit_c.py` translates ARM/Thumb-2/VFPv3/NEON
  semantics to C11, fixing entry rotation for tail-merged blocks. `recomp/emit_all.py` emits
  121 chunks + `table.c` + `recomp_decls.h` (122 TUs).
- `recomp/link_all.py` compiles chunks with WinLibs GCC (`-std=c11 -O2 -fno-ident
  -march=x86-64 -mtune=generic`).
- `tools/build_win.py` compiles `runtime/*.c`, embeds icon/version resource
  (`runtime/asphalt6.rc`), links all objects with static MinGW/UCRT into `build/asphalt6.exe`
  (release stripped build: `python tools\build_win.py --release`).
- `tools/patch_guest.py` converts the armv7 Mach-O into the 8 MiB `build/guest.bin` memory
  image (loads segments, binds/rebase tables, ObjC metadata, synthetic arena). `--test-ctors`
  verifies all 417 `__mod_init_func` constructors run.

## 4. Bootstrapping the host runtime

Booting `_start` on Win64 required implementing the iOS/ARM environment incrementally:
- Mach-O dyld imports dispatched to host shims (`runtime/imports.c`): libSystem/POSIX,
  CoreGraphics/UIKit helpers, libstdc++ ABI, pthreads, zlib, filesystem/stdio.
- Apple ARMv7 variadic ABI: doubles are packed into two consecutive 4-byte words (not 8-byte
  aligned pairs); fixed in `va_arm_u64`/`flex_u64`. This immediately fixed broken Career map
  text/values.
- libstdc++ layout fixes: synthetic `ostringstream` VTT/VTV tables; `_Rep::_S_create` returns
  `_Rep*` base (data at +12), `_M_destroy` frees base; guest inline `basic_stringbuf::str()`.
- Minimal ObjC2 runtime/UIKit host (`runtime/objc_runtime.c`): class/selector registry, message
  dispatch, UI controls/view geometry, touches, timers, alerts, movie notifications, NSBundle,
  NSUserDefaults persistence.
- VFS (`runtime/vfs.c`): resolve `/var/mobile/.../Asphalt6.app/...` to the read-only extracted
  bundle; redirect all writes to `userdata/`.

## 5. Graphics, presentation and performance

- ANGLE EGL/GLES2 window + virtual portrait guest FBO in `runtime/gl_win32.c`; dynamic aspect
  maps 16:9 to guest portrait `768x1366` (logical landscape `1366x768`) or 4:3 to `768x1024`.
- PostEffects plain `1024x1024` null RT redirected to an internal `next_pow2(logical)*k`
  texture; composite UV mismatch removed (3D shift/zoom fixed).
- Car-body reflection snapshot `R` updated before first reflection-program draw each frame,
  with corrected `vCoord2` orientation, so paint reflects the city/sky (not the car itself).
- Minimap 2D WVP x-axis rescale inside the virtual RT.
- Crisp output: default SSAA=4 + MSAA=4x, D3D anisotropic 16x; F3 PC overlay and in-game
  Graphics Settings for resolution/aspect/quality/LOD/draw distance/aniso/FOV/FPS/VSync.
- Far draw distance: hooked `DeviceConfig::GetDeviceFactorLOD` → 0.05, scaled small track far
  clips (up to 8x at Ultra, preserving 100000 ceiling), multiplied object culling radius.

## 6. Gameplay, input, UI and audio

- Input: mouse/touch coordinates mapped dynamically to guest canvas (`asphalt6_*` transforms);
  keyboard/controller actions mirror into native `GamePadManager::GamePadEvt` (`0x1` throttle,
  `0x2` brake, `0x4`/`0x8` steer, `0x200` nitro); tilt bridge for sensor steering mode.
- Authentic brake cancels nitro: `GP_RaceNormal::ExecuteGPUpdate` hook asserts HUD brake field
  `this+0x38` when keyboard brake is held, so engine `HandleBreak`/`HandleNitroHQ` run
  unmodified.
- Camera: instead of raw mask `0x40` (which cycles ~40 raw presets), set `GP_RaceNormal+0x41` so
  `UpdateCameraMode` cycles `cameraUsed` 0..2 (near / far / bumper) authentically.
- Pause: `ESC`/`P` (or pad `Start`) calls engine `GS_Race::PauseToIGM` and resumes via
  `SetGamePause`/IGM flags; race state tracked through `GS_Race::StateUpdate`.
- PC settings: native-styled `CONTROLS SETTINGS` panel (7 bindable actions, keyboard + XInput/
  generic joystick, `controls.cfg` v2 with legacy migration) and `GRAPHICS SETTINGS` panel
  (`video.cfg`), shown on the game's Controls/Visuals options pages in main menu and pause menu.
- Audio: WinMM waveOut mixer + AudioSession shims; `'chbd'` Float32 buffer duration fix makes
  Vox engine pitch track RPM/gears instead of freezing.

## 7. End-user installer and release hygiene

- `installer/Program.cs` + `installer/setup.rc` + `installer/setup.manifest` +
  `tools/build_installer.py` produce `build\installer\Asphalt6_Installer.exe` using Microsoft
  `.NET 4` `csc.exe` with the payload stored uncompressed in RCDATA `101` (`rsrc-stored`), the
  same AV-friendly shape as the Android recomp installers.
- The game EXE itself was cleaned for distribution: installer code/embedded resources removed
  from the game build, generated low-entropy BMP icon, GCC ident sections stripped
  (`-fno-ident`), OS/subsystem 6.0 + ASLR/NX/TS-aware linker metadata, complete version info,
  offline socket stubs/no WS2_32/CRT-utility imports, runtime-allocated dispatch LUT (small
  `.bss`), and valid PE checksum.
- Release v0.0.1 is explicitly **early access**; the installer and game EXE are unsigned and
  one low-confidence ML engine (Elastic) still raises a false positive on VirusTotal at the
  time of publishing.

## 8. Verification discipline

- `docs/06-EVIDENCE.md` records each verified change with exact addresses, hooks, decompile
  references, logs and capture findings. `docs/05-STATE.md` is the live state/usage ledger.
- Regression checks: `--test-ctors` (`CTORS_OK count=417`), headless paced captures,
  scripted input flows (splash → menu → Career → car select → race → pause/settings →
  post-race return), full SHA-256 comparisons of installed assets, and isolated installer runs.
