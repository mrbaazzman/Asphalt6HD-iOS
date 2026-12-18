# 02 — Architecture

## Execution model

Asphalt 6 HD iOS v1.1.6 is an ARMv7 Mach-O application (`Payload/Asphalt6.app/Asphalt6`, fat
binary with armv6 + armv7 slices; we compile the **armv7** slice). The port is a **pure static
recompilation**:

1. Every executable ARM/Thumb instruction is translated from Ghidra P-code to C11 ahead of
   time (`recomp/emit_c.py`) into 121 translation units (`build/gen/chunk_*.c`) plus a function
   table (`table.c`, `recomp_decls.h`).
2. Each translated function has the signature
   `void fn_XXXXXXXX(Cpu *c, uint8_t *mem)`: `Cpu` holds ARM `r0..r12`, `sp`, `lr`, `pc`, CPSR
   flags, VFP/NEON register file (`vfp.u8/u32/u64/f32/f64`), multiply/exclusive state; `mem` is
   the 8 MiB guest image (`tools/patch_guest.py`). Guest loads/stores use the helpers in
   `runtime/mem.h`.
3. Calls between guest functions go through `runtime/dispatch.c`: `call_target(c, mem, va)`
   resolves the translated function via the runtime-allocated `g_fn_lut`; `call_indirect`
   handles dynamic targets (including sentinel import stubs); `call_import` resolves Mach-O
   lazy/weak bind stubs to host implementations in `runtime/imports.c`. `dispatch_hook_fn` is
   the single override mechanism used for small, targeted native hooks.
4. `runtime/main_win32.c` loads `guest.bin` into the `VirtualAlloc` guest arena, initializes
   dispatch/overrides/allocator/VFS/ObjC runtime, runs all **417** `__mod_init_func`
   constructors, and enters the original `start` at guest VA `0x000cd214`. Execution stays
   native inside the recompiled game loop; there is no interpreter or JIT.

## Recompiler pipeline

| Stage | Files | Role |
|---|---|---|
| Census | `tools/macho_census.py`, `tools/instruction_census.py` | Parse fat/armv7 Mach-O, exports, bind info, ObjC metadata, instruction census |
| P-code dump | `recomp/ghidra_scripts/DumpPcode.java`, `AddAndDumpFunctions.java`, `tools/dump_pcode.py` | Ghidra headless fixed project on armv7 slice; emits P-code TSV (`analysis/reports/pcode_all.tsv`) |
| Emitter | `recomp/pcode.py`, `recomp/emit_c.py`, `recomp/emit_all.py` | Lifts ARM/Thumb-2/VFP/NEON P-code to C11; handles entry rotation for tail-merged blocks; emits chunks + function table |
| Compile/link | `recomp/link_all.py`, `tools/build_win.py` | Compiles chunks with WinLibs GCC (`-O2 -fno-ident -march=x86-64 -mtune=generic`), links runtime + MinGW static CRT to `build/asphalt6.exe` (dev) / `build/release/asphalt6.exe` (stripped portable) |
| Guest image | `tools/patch_guest.py` | Relocates the armv7 Mach-O segments/imports/ObjC metadata into the 8 MiB `guest.bin` image (synthetic arena for guest VA objects) |

## Native runtime (`runtime/`)

- **`dispatch.c`** — O(1) translated-function lookup (`g_fn_lut` allocated at startup with
  `VirtualAlloc`), import-stub dispatch, optional trace dump, `dispatch_hook_fn` override API.
  All hooks are installed in `overrides_init()` (`overrides.c`).
- **`cpu.h`, `mem.h`, `alloc.h/.c`** — ARM CPU/VFP state, guest memory accessors, guest heap.
- **`objc_runtime.c/.h`** — minimal ObjC2 runtime and UIKit shim: class/selector tables,
  message send, `NSString`/`NSBundle`/`NSUserDefaults`, `UIApplication`/`UIWindow`/`UIView`/
  `UIViewController`/`UIAlertView`/`UITouch`/`NSTimer`/`MPMoviePlayerController`/`GameKit`/
  `AVAudioSession`/`CMMotionManager` host objects; mouse/touch delivery; preferences persist to
  `userdata/Library/Preferences/defaults.txt`.
- **`imports.c`** — maps the iOS/Mach-O import table (libSystem/POSIX, CoreGraphics/UIKit
  helpers, C++/libstdc++ runtime, pthreads, zlib, etc.) onto Win32/host equivalents. Key ABI
  fixes: Apple ARMv7 variadic doubles packed as two consecutive 4-byte words (`arg_u64`/
  `flex_u64`), libstdc++ `_Rep` allocator layout, synthetic `ostringstream` VTT/VTV tables.
  Guest sockets are offline deterministic stubs (no Winsock/WS2_32 import); `rand`/`srand` use
  a local LCG.
- **`gl_win32.c/.h`** — Win32 window + ANGLE EGL/GLES2 (`libEGL.dll`, `libGLESv2.dll`,
  `d3dcompiler_47.dll`); virtual portrait guest FBO (`768x1366` for 16:9, `768x1024` for 4:3)
  with landscape logical canvas (`1366x768`); SSAA/MSAA; PostEffects RT virtualization to
  `next_pow2(logical)*k`; car-body reflection snapshot (`R`) taken before first reflection draw;
  minimap 2D WVP rescale; PC UI overlay rendering; mouse/keyboard routing.
- **`vfs.c/.h`** — read-only bundle mapping: installed `<InstallDir>\Payload\Asphalt6.app\`,
  dev `analysis\ipa_extract\Payload\Asphalt6.app`; all writes redirected to `userdata/`
  (`<InstallDir>\userdata` standalone, `build\userdata` dev); no asset copying/modification.
- **`audio_win32.c/.h`** — AVAudioSession/AudioUnit-style bridge to WinMM `waveOut` stereo
  44.1 kHz mixer; Vox engine sound pitch smoothing fixed by returning `'chbd'` as Float32
  `AUDIO_FRAMES / g_sample_rate`; optional `--capture-audio` WAV capture.
- **`video.c/.h`, `resolution.c/.h`** — PC graphics settings persistence
  (`userdata/video.cfg`), resolution/aspect/SSAA/fullscreen policy, design/guest coordinate
  transforms (`asphalt6_win_to_design`, `asphalt6_design_to_win`, `asphalt6_win_to_guest_touch`,
  `asphalt6_design_to_guest_touch`).
- **`controls.c/.h`** — 7 race actions (`THROTTLE`, `BRAKE`, `STEER LEFT`, `STEER RIGHT`,
  `NITRO`, `CAMERA`, `PAUSE`), persistent `userdata/controls.cfg` v2, keyboard + XInput 1–4 /
  WinMM generic joystick polling, capture/listen support.
- **`pc_ui.c/.h`** — native-styled in-game **GRAPHICS SETTINGS** (Visuals options page) and
  **CONTROLS SETTINGS** (Controls options page) panels, F3 PC DISPLAY overlay, options-page
  tracking. Both main and pause Options pages are supported.
- **`overrides.c/.h`** — small `dispatch_hook_fn` bridges: native `GamePadEvt` input, HUD
  brake-field bridge (authentic brake cancels nitro), HUD camera action (`GP_RaceNormal+0x41`
  → 3 authentic near/far/bumper views), pause menu via `GS_Race::PauseToIGM`/`SetGamePause`,
  Options page hooks, ultra LOD/far-clip/culling hooks.
- **`main_win32.c`** — startup, crash handler, watchdog, command-line/env options, guest init,
  constructor run (`CTORS_OK count=417`), entry into `_start`.

## Installer

- **`installer/Program.cs`** (`.NET 4` WinForms, compiled with Microsoft `csc.exe`):
  single-file GUI setup `Asphalt6_Installer.exe`. Payload (clean `Asphalt6.exe` + `guest.bin` +
  `libEGL.dll` + `libGLESv2.dll` + `d3dcompiler_47.dll`) is stored uncompressed as a ZIP in
  RCDATA `101` (`rsrc-stored`), same approach as the Android recomp installers.
- Validation: requires IPA v1.1.6 (`Info.plist` contains `1.1.6`, `data/file000000.dat`,
  `file000001.dat`, `file00a.bin`, >=4000 app files); extracts the payload then all
  `Payload/Asphalt6.app/*` files unmodified to `<InstallDir>\Payload\Asphalt6.app\`; optional
  desktop shortcut; CLI `--ipa/--game`, `--install-dir/--dest`, `--silent`, `--no-desktop`.
- The installed `Asphalt6.exe` is the **pure cleaned game executable** (not the installer):
  low-entropy icon, no embedded helper resources or installer code, no Winsock imports, modern
  PE metadata/checksum, MIT version metadata.

## Data / save locations

- Standalone: `<InstallDir>\Asphalt6.exe`, `guest.bin`, ANGLE DLLs,
  `<InstallDir>\Payload\Asphalt6.app\`, `<InstallDir>\userdata\`.
- Dev: `build\userdata\` for saves/settings/captures; original IPA/analysis files untouched.
