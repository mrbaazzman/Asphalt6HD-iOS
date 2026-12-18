# 04 — Roadmap

> **Status: v0.0.1 Early Access.** The port is playable end-to-end, but this is the first public
> release and not feature-complete/polished. Treat bugs and rough edges as expected.

## M0 — Reconnaissance and target specification — DONE

- [x] Original IPA recorded/hashed (immutable, not committed)
- [x] Fat Mach-O armv6/armv7 slices identified; armv7 selected (`0x1000`, entry `0x000cd214`)
- [x] Mach-O/ObjC2/dyld import/export census and instruction census
- [x] Project rules, target, live state and evidence ledger written

## M1 — Static translation pipeline — DONE

- [x] Ghidra headless P-code dump (18,115 functions / 1,544,918 instructions)
- [x] ARM/Thumb-2/VFPv3/NEON P-code → C11 emitter with entry-rotation fix
- [x] 121 chunks + table compile cleanly with WinLibs GCC
- [x] Coverage checks and Ghidra helper scripts included

## M2 — Guest image and boot — DONE

- [x] `tools/patch_guest.py` builds `build/guest.bin` from the armv7 slice
- [x] Runtime import bridge, Apple ARMv7 vararg ABI, libstdc++ fixes
- [x] Minimal ObjC2 runtime/UIKit host (`NSBundle`, defaults, timers, touches, movies)
- [x] All 417 constructors and original `_start` run (`--test-ctors`)

## M3 — Graphics, audio, UI, gameplay — DONE for v0.0.1

- [x] ANGLE GLES2 renderer, virtual portrait FBO, true 16:9 layout, 4x SSAA + 4x MSAA
- [x] PostEffects RT virtualization, car reflection snapshot, minimap correction
- [x] Menus, Career, car select, intro, live race HUD, pause menu, post-race menu return
- [x] WinMM waveOut audio, Vox engine sound RPM/gear pitch tracking (`'chbd'` fix)
- [x] Far draw distance/LOD/culling hooks, anisotropic 16x, PC Graphics Settings panel
- [x] Keyboard/XInput/generic controller controls, 7-action Controls Settings panel
- [x] Authentic 3-view camera cycle and brake-cancels-nitro bridge

## M4 — Distribution — DONE for v0.0.1

- [x] Clean pure game EXE (`build/release/asphalt6.exe`)
- [x] Single-file `.NET 4` installer (`build/installer/Asphalt6_Installer.exe`) extracting
      only from the user's unmodified v1.1.6 IPA
- [x] Documentation, MIT license/NOTICE, GitHub v0.0.1 early-access release

## Next (post-early-access ideas)

- [ ] Investigate/eliminate remaining single-engine heuristic false positive (Elastic ML)
- [ ] Broader compatibility testing across Windows 10/11 GPUs/drivers and cars/tracks
- [ ] Optional controller navigation through menus
- [ ] Optional runtime MSAA/SSAA controls inside Graphics Settings
- [ ] Uninstaller/cleanup polish and installer UX refinements
- [ ] Community bug reports and broader race/soak testing
