# Asphalt 6: Adrenaline HD (iOS v1.1.6) - Native Windows x86-64 Port

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/mrbaazzman)

> ## ⚠️ VERY EARLY ACCESS (v0.0.1)
> This is the **first public early-access build** of the iOS static-recompilation PC port.
> It boots, renders the menus/3D race, and is playable from the installer, but expect rough
> edges and incomplete polish. The binaries are **unsigned**, so some heuristic AV engines may
> still report a false positive (currently 1/69 on VirusTotal: Elastic low-confidence ML).
> Do **not** redistribute game assets; supply your own legally owned IPA.

Static ARMv7 (iOS Mach-O) → Ghidra P-code → C11 → native Windows x86-64 recompilation of
**Asphalt 6: Adrenaline HD v1.1.6**. No emulator, no JIT, no interpreter, and no Android/iOS
runtime is shipped — every ARM instruction is lifted and compiled ahead of time, and the original
IPA assets are read-only inputs.

- **No copyrighted game assets are included**: you must supply your own legal
  **Asphalt 6: Adrenaline HD v1.1.6 IPA**.
- The IPA and `Payload/Asphalt6.app/` files remain strictly unmodified read-only inputs.
- Saves and settings go to `<InstallDir>\userdata\` in standalone installs (or `build\userdata\`
  in developer builds).

## Quick Start

### Option A - Standalone Installer (Early Access v0.0.1)

Download **`Asphalt6_Installer.exe`** from GitHub Releases (v0.0.1):

1. Run `Asphalt6_Installer.exe`.
2. Select your **Asphalt 6: Adrenaline HD v1.1.6 IPA** (for example
   `Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa`).
3. Choose the install folder (default `C:\Games\Asphalt 6 HD`), optionally keep
   **Create Desktop shortcut** checked, and click **Install**.
4. Launch **`Asphalt6.exe`** from the install folder or desktop shortcut.
5. In race: use the PC controls below. Open **Options → Controls → CONTROLS SETTINGS** to
   rebind keyboard/controller actions, or **Options → Visuals → GRAPHICS SETTINGS** for PC
   display/quality options (these pages are also available from the pause menu).
6. Press **F3** for the PC DISPLAY overlay and **F11 / Alt+Enter** to toggle fullscreen.

The single-file installer is built with `.NET 4` `csc.exe` using stored RCDATA packaging; it
extracts the cleaned native game executable (`Asphalt6.exe`), `guest.bin`, ANGLE DLLs, and the
unmodified IPA app resources under `<InstallDir>\Payload\Asphalt6.app\`. No internet connection
or build tools are required during installation.

### Option B - Command-Line / Developer Build

Requirements:
- Windows 10/11 x64
- Python 3.12
- WinLibs MinGW-w64 GCC (UCRT) — set `CC` or install to the default WinGet package location
- Ghidra (WSL) only if regenerating P-code from the IPA binary
- ANGLE DLLs: `libEGL.dll`, `libGLESv2.dll`, `d3dcompiler_47.dll` placed in `build\` or a
  directory passed via `ASPHALT6_ANGLE_DIR`
- Your own legally owned IPA extracted locally to `analysis\ipa_extract\` (not committed)

Generate the guest image, build, and run:

```powershell
python tools\patch_guest.py
python tools\build_win.py
.\build\asphalt6.exe --windowed --width 1280 --height 720 --root .
```

Build the single-file installer:

```powershell
python tools\build_installer.py
# -> build\installer\Asphalt6_Installer.exe
```

See `docs\03-STRATEGY.md` for the full static-recompilation workflow (IPA/Mach-O → Ghidra
P-code → C11 emitter → runtime → installer).

## Controls (Keyboard, Mouse & XInput Gamepad)

Default PC Controls Settings bindings (all rebindable in **CONTROLS SETTINGS**):

| Action | Keyboard | Controller |
|---|---|---|
| Throttle | `W` + `Up` | `RT` |
| Brake | `S` + `Down` + `Shift` + `B` | `LT` |
| Steer Left | `A` + `Left` | `LS Left` |
| Steer Right | `D` + `Right` | `LS Right` |
| Nitro | `Space` + `N` | `A` |
| Camera | `C` | `Y` |
| Pause | `Esc` + `P` | `Start` |

- **Camera** cycles the game's 3 authentic views (near / far / bumper) with the engine's
  authentic camera transition.
- **Pause** opens the game's own in-game pause menu; press again to resume.
- **Menus**: mouse/touch clicks (mapped to the original iOS canvas), with the game's own
  Options pages for Controls/Visuals/Sounds/Help.
- **F3**: PC DISPLAY overlay (resolution, aspect, quality, draw distance, aniso, FOV, FPS cap,
  VSync, Reset, Save & Back). **F11 / Alt+Enter**: fullscreen toggle.

## Runtime Environment Variables

- `ASPHALT6_WIDTH` / `ASPHALT6_HEIGHT`: startup window size override.
- `ASPHALT6_WINDOWED=1`: start windowed.
- `ASPHALT6_ANGLE_DIR`: directory containing ANGLE `libEGL.dll` / `libGLESv2.dll`.
- `ASPHALT6_SSAA=1..4`: internal 3D supersampling factor (default 4).
- `ASPHALT6_MSAA=0..8`: hardware MSAA samples (default 4).
- `ASPHALT6_QUALITY=0..3`, `ASPHALT6_DRAW_DIST=0..3`, `ASPHALT6_ANISO=0..4`,
  `ASPHALT6_FOV=0..2`, `ASPHALT6_FPS=0..4`, `ASPHALT6_VSYNC=0/1`,
  `ASPHALT6_ASPECT=0..4`: override PC graphics settings.
- `ASPHALT6_HEADLESS_PACE=1`: pace headless test runs at 60 Hz.
- `ASPHALT6_FAR_MULT`, `ASPHALT6_CULL_MULT`, `ASPHALT6_LOD_FACTOR`: far draw/culling/LOD tuning.
- `FF_SCRIPT_INPUT` / `--script`: deterministic macro input for testing
  (`tap@f:x,y;hold@f0-f1:x,y;key@f0-f1:KEY`).
- `FF_WATCHDOG=<seconds>`, `FF_TRACE=1`, `FF_GL_LOG=1`: development diagnostics.

## Early Access Notes / Known Limitations

- Tested with the iOS **v1.1.6** IPA only; other versions are not supported.
- Multiplayer/network services are intentionally offline stubbed; single-player Menus, Career,
  Car Select, Race, Pause, Graphics Settings, and Controls Settings are implemented.
- The installer and game EXE are unsigned early-access binaries; heuristic AV engines can
  occasionally false-positive (Elastic ML was the last remaining alert at release time).
- ANGLE/GCC/Windows/Direct3D driver combinations may vary; report exact system details with bugs.
- No installer uninstaller/registry integration yet; delete the install folder and user shortcut
  to remove.

## Architecture Overview

- `recomp/`: Ghidra P-code → C11 emitter (`emit_c.py`, `emit_all.py`), chunk linker
  (`link_all.py`), coverage tooling, and Ghidra headless scripts.
- `tools/`: IPA/Mach-O census, guest image builder (`patch_guest.py`), Win32 build scripts
  (`build_win.py`, `build_installer.py`), prerequisite checks.
- `runtime/`: native host layer: Win32/ANGLE graphics (`gl_win32.c`), import bridge
  (`imports.c`), minimal ObjC2/UIKit runtime (`objc_runtime.c`), WinMM audio
  (`audio_win32.c`), VFS (`vfs.c`), controls (`controls.c`), PC UI (`pc_ui.c`), video settings
  (`video.c`, `resolution.c`), and engine hooks (`overrides.c`).
- `installer/`: single-file `.NET 4` WinForms setup (`Program.cs`, `setup.rc`,
  `setup.manifest`).
- `docs/`: rules, target spec, architecture, strategy, roadmap, live state and evidence ledger.

Detailed documentation:
- `docs/00-RULES.md` — non-negotiable project rules
- `docs/01-TARGET.md` — IPA/Mach-O target facts
- `docs/02-ARCHITECTURE.md` — port architecture
- `docs/03-STRATEGY.md` — how the port was built, step by step
- `docs/04-ROADMAP.md` — milestones and early-access status
- `docs/05-STATE.md` — live state
- `docs/06-EVIDENCE.md` — verified evidence ledger

## Legal & Support

See `LICENSE` (MIT for all host code/tooling/docs) and `NOTICE.md`. This is an unofficial
preservation project and is not affiliated with Gameloft SE. You must provide your own legal
IPA; no copyrighted game assets are distributed here.

If you find this project useful: **Ko-fi** — https://ko-fi.com/mrbaazzman
