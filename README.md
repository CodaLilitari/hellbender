# Hellbender: Static Recompilation

Static recompilation of **Hellbender** (Terminal Reality for Microsoft, 1996),
the sequel to [Fury3](https://github.com/sp00nznet/fury3) on the same
voxel-terrain engine, from its shipping `HELLBEND.EXE` to native C. A 32-bit
host runs the lifted game on Windows, through Windows' own DLLs, and on
Linux, through pcrecomp's own Win32 layer, with no Wine. No emulator, and
nothing from IDA: every line comes from the binary, through the
[pcrecomp](https://github.com/CodaLilitari/pcrecomp/tree/hellbender-linux-needs)
toolchain (`hellbender-linux-needs`, forked from
[sp00nznet/pcrecomp](https://github.com/sp00nznet/pcrecomp)).

## Status

**Full Linux (`runtime/win32hle`) and Windows (`runtime/native32`) parity.**
From a fresh clone it catalogs, lifts (`9,362` functions, **0 errors**, 100%
live callable coverage), and builds natively on both Windows and Linux. Both
platforms support the full 23-mission campaign through the Mission 23 victory
cutscene (`ending.smk` + `credits.smk`), Smacker FMVs, Redbook CD audio
(`--cue`) with `.MOD` fallback, Save/Restore, high-resolution scaling
(`--res WxH`, F4/F10/F11/F12, `hellbender-recomp.ini`), gamepads
(XInput on Windows, SDL2 `SDL_GameController` on Linux, plus `--fake-pad`),
and DirectPlay 1.0 TCP/UDP LAN/loopback multiplayer verified all the way into
live 2-player 3D flight. On Linux, `win32hle` draws all Win95 dialogs,
controls, owner-draw buttons/combos, the `Game | View | Options | Help` menu
bar, the 4-tab `Options -> Settings...` property sheet, and an interactive
Save/Open file dialog natively via SDL2.

| Stage | State |
|---|---|
| Version recompiled | `HELLBEND.EXE`, 1,685,504 bytes, MS Link 3.10, MFC 4; byte-identical to the retail disc's; no copy protection in the file |
| Lift | **9,362** functions in the dispatch table (87.9% of `.text`, **100% live callable coverage** incl. `0x0049E0E0`), **0 errors**; pcrecomp `cpp/rtti.py`, `disasm32` and `drive32`, no IDA |
| Windows | `runtime/native32`: full campaign (Mission 1 through Mission 23 victory `ending.smk` + `credits.smk`), Smacker movies, `--cue` CDDA / `.MOD`, Save & Restore, XInput pad, D3D11 presenter, DirectPlay 1.0 LAN/loopback 2-player flight |
| Linux | `runtime/win32hle`, gcc `-m32` + SDL2 (no Wine): drawn Win95 dialogs/controls + Menu `129` + 4-tab `Options -> Settings...` `PropertySheetA` + interactive File Open/Save, clean-room `SMK2` movies (all 32 retail `.SMK`s), `--cue` CDDA / `.MOD`, SDL2 gamepad, `--res` + F10/INI, Save & Restore, full 23-mission campaign + victory cutscenes, DirectPlay 1.0 LAN/loopback 2-player flight |
| Window | Shared presenter (D3D11 on Windows, SDL2 on Linux): resizable window, `--res WxH`, sharp/smooth/CRT/nearest/integer scaling, F11/Alt+Enter/F4 fullscreen, F10 settings menu, `hellbender-recomp.ini`; `--classic` on Windows |
| Pad | XInput (Windows) and SDL2 `SDL_GameController` (Linux) driving the game's own joystick code and flight model; `--no-pad` and scripted `--fake-pad` on both |
| Sound & CDDA | 11 kHz stereo waveOut mix + optional `--cue` BIN/CUE Redbook CD audio (`44.1 kHz` stereo, with clean `.MOD` fallback when no `.cue` is present); exact `--wav` capture on both |
| Movies | Native `SMACKW32.DLL` on Windows; clean-room pure-C `SMK2`/`SMK4` video + audio decoder on Linux (all 32 `.SMK` files in `system\Story`, 21,379 frames validated) |
| Multiplayer | Cross-platform DirectPlay 1.0 Service Provider (`dpwsock.dll` / `dpsocket.dll` TCP star + UDP session discovery, loopback `127.0.0.1` bind by default, `--mp-host` / `--mp-port` / `--mp-bind`, `--native-dplay` opt-out on Windows), verified to live 2-player 3D flight in `Box Forest` on both |
| Setup | `Setup.cmd` / `tools/setup.ps1` (Windows) and `setup.sh` (Linux), both verified from fresh clones |

[docs/bringup.md](docs/bringup.md) logs every wall hit on Windows and Linux and its fix.

## Screenshots

### Linux (`runtime/win32hle`, native SDL2, no Wine)

| Quick Configuration (265) | Options -> Settings (`PropertySheetA`) |
|:---:|:---:|
| ![Quick Configuration on Linux](docs/screenshots/linux-quickconfig.png) | ![Options PropertySheet on Linux](docs/screenshots/linux-options.png) |

| Mission 1 at 1280x960 (`--fake-pad` banking & lasers) | Live 2-player DirectPlay 1.0 flight (`Box Forest`) |
|:---:|:---:|
| ![Mission 1 1280x960 on Linux](docs/screenshots/linux-mission1-1280.png) | ![2-player multiplayer flight on Linux](docs/screenshots/linux-multiplayer.png) |

### Windows (`runtime/native32`, D3D11 presenter)

| Title | Intro movie | Mission 1 |
|:---:|:---:|:---:|
| ![The title](docs/screenshots/title.png) | ![The intro movie](docs/screenshots/intro.png) | ![Mission 1](docs/screenshots/mission1.png) |

![The pad alone, --fake-pad on Windows, at 1280x960: before (top left), left stick right (top right), A fires (bottom left), left stick up (bottom right)](docs/screenshots/pad.png)

## What the remaster adds

- **Shared presenter & scaling (Windows & Linux):** resizable window at any
  size with sharp, smooth, CRT, nearest, or integer scaling (`--scale`),
  blur or black sidebars (`--bars`), borderless fullscreen via F11,
  Alt+Enter, or the game's own F4, an F10 in-game settings overlay, and
  persistent `hellbender-recomp.ini` beside the Windows binary or in the
  launch directory on Linux. On Linux, toggling fullscreen or cycling
  filters saves the changed setting and keeps unrelated command-line
  overrides temporary.
- **High resolution:** `--res 1280x960` (any multiple-of-4 size up to
  `3840x2160`, or `[display] resolution` in `hellbender-recomp.ini`).
- **Native Win95 UI on Linux:** opt-in `win32hle` Win95 compositor drawing
  Quick Configuration (`265`, with full background artwork, owner-draw
  metallic buttons, and owner-draw combos), New Game (`502`), the
  `Game | View | Options | Help` menu bar, the 4-tab `Options -> Settings...`
  `PropertySheetA`, multiplayer setup/lobby/ship-selection dialogs, and an
  interactive Save/Open file dialog.
- **Gamepad support (Windows & Linux):** XInput on Windows and SDL2
  `SDL_GameController` with hotplug on Linux drive the game's own joystick
  code so its analog flight model and button settings apply:
  - Left stick: pitch and yaw.
  - A or RT: fire. B: next weapon.
  - RB and LB: throttle up and down.
  - Right stick: roll.
  - Y: Enter. Start: Esc.
- **Movies & CD audio:** automatic `system\Story` discovery when
  `HELLBEND.INI`'s `[CD-ROM] CDROMPath` is empty or points to a missing
  drive (using native `SMACKW32.DLL` on Windows and a clean-room pure-C
  `SMK2`/`SMK4` decoder on Linux), plus optional Redbook CD audio via
  `--cue FILE.cue` (or auto-detected `*.cue` in the game folder) with clean
  `.MOD` music fallback when no disc image is present.
- **LAN / loopback multiplayer:** cross-platform DirectPlay 1.0 Service
  Provider (`dpwsock.dll` / `dpsocket.dll`) using UDP session discovery
  (`port+1`) and a framed TCP star (`port`, default `2300`), working out of
  the box on both Linux and Windows (`--mp-host` / `--mp-port` / `--mp-bind`).
  Listening sockets bind `127.0.0.1` (loopback) by default; pass
  `--mp-bind 0.0.0.0` (or `HB_MP_BIND=0.0.0.0`) to host on LAN or cross-OS.
- **`--classic` (Windows):** the game in its original Win32 windows.

## Getting Started

You need **your own Hellbender** CD. The game folder is the one its setup
makes, or the CD's files copied out:

- `HELLBEND.EXE` (and `SMACKW32.DLL` on Windows);
- `system\GAME.POD`, `STARTUP.POD`, `HELLBEND.INI` and `HELLBEND.INF`;
- `system\Story\` for the movies (optional);
- a Redbook `.cue`/`.bin` disc image for CD audio (optional; `.MOD` music
  plays automatically without one).

Nothing from the game is in this repository or downloaded for you. The lifted
C is generated on your machine, into the gitignored `src/recomp/gen/`.

### The setup scripts

Both setup scripts clone `CodaLilitari/pcrecomp` (`hellbender-linux-needs` by
default; override with `PCRECOMP_URL` / `PCRECOMP_BRANCH`), verify required
runtime symbols, link the game folder, catalog, lift, build, and create a
launcher shortcut. Setup reuses the function catalog and lift after a successful
run with matching inputs. It always runs incremental CMake configuration and
build. Use `--force` on Linux or `-Force` on Windows to regenerate both steps.
If the two Hellbender projects are neighbours, set `PCRECOMP` separately for
each one so they use the intended toolkit branches.

Run `python -B tools/test_setup.py` to test recovery after a failed lift
with synthetic inputs. This check requires only Python. On Linux,
`tools/test_config.c` checks that writing the host settings preserves
Windows options and custom sections. Its header gives the build command.

**Windows:**

1. Clone or download this repository into a folder with ~2 GB free.
2. Double-click **`Setup.cmd`** (or run
   `Setup.cmd -GameDir D:\HELLBEND -Yes`).
3. Play with the **`Hellbender`** shortcut in that folder.

**Linux:**

```bash
./setup.sh --game-dir ~/HELLBEND
./Hellbender.sh
```

If any build packages are missing, `setup.sh` prints the exact `apt`, `dnf`,
or `pacman` install command and exits cleanly.

### Step by step

Windows needs Python 3.10+ with `pefile` and `capstone`, and Visual Studio
2022+ C++ x86 tools. Clone pcrecomp next to this folder, or set `PCRECOMP`:

```cmd
git clone -b hellbender-linux-needs https://github.com/CodaLilitari/pcrecomp ..\pcrecomp
mklink /J game D:\HELLBEND
py -3 tools\catalog.py     & rem the function catalog
py -3 run_lift.py          & rem the lifted C
build.cmd                  & rem build\hellbender.exe
build\hellbender.exe --run
```

Linux (Debian 13 or Ubuntu):

```bash
sudo dpkg --add-architecture i386 && sudo apt update
sudo apt install gcc-multilib cmake ninja-build pkg-config git python3-pefile python3-capstone \
     fonts-liberation libsdl2-dev:i386 libsdl2-ttf-dev:i386
git clone -b hellbender-linux-needs https://github.com/CodaLilitari/pcrecomp ../pcrecomp
ln -s ~/HELLBEND game
python3 tools/catalog.py
python3 run_lift.py
./build-linux.sh           # build-linux/hellbender
build-linux/hellbender --run
```

The last line of `run_lift.py` should read `9362 functions in the dispatch
table, lift errors 0, unimplemented instructions 0`. Running either binary
without `--run` maps and binds the image (0 unresolved imports), then exits.

Common trip-ups:

- On Windows, `python` may open the Microsoft Store; `py -3` does not.
- A Python installed just now needs a new terminal window before it is on
  PATH.
- A small install leaves `GAME.POD` on the CD: copy `system\GAME.POD` into
  the game folder or keep the CD mounted.

## Usage

Most runtime options are shared across Windows (`build\hellbender.exe`) and
Linux (`build-linux/hellbender`):

```text
--run                              launch the game (omitting it performs a map+bind dry run)
--game DIR                         game folder (default: game/)
--res WxH                          render resolution, e.g. 1280x960 (320x200..3840x2160, multiples of 4)
--scale MODE                       sharp | smooth | crt | nearest | integer
--bars MODE                        blur | black
--fullscreen | --windowed          override fullscreen state for this run
--classic                          (Windows) use the original 1996 Win32 windows
--start MODE                       (Linux) dialog (default: drawn Quick Config 265) | menu | new |
                                   multiplayer | restore | demo | close
--save NAME                        (Linux) deterministic data/NAME.hel for Save/Restore (interactive
                                   runs without --save open a drawn Win95 file dialog)
--cue FILE.cue                     Redbook BIN/CUE image for CD audio (also auto-detects *.cue in game/)
--no-pad                           disable XInput / SDL2 gamepad provider
--mp-host HOST                     DirectPlay 1.0 discovery/join host IP (or env HB_MP_HOST)
--mp-port PORT                     DirectPlay 1.0 TCP port, UDP on port+1 (default 2300; env HB_MP_PORT)
--mp-bind ADDR                     DirectPlay 1.0 host bind address (default 127.0.0.1; use 0.0.0.0 for LAN; env HB_MP_BIND)
--native-dplay                     (Windows) bypass built-in DirectPlay 1.0 SP and load retail dpwsock.dll
--wav FILE.wav                     record game audio to a WAV file (exact RIFF/data headers)
```

In-game controls: `F2` New Game, `Enter` Begin Mission, `Esc` skip movie /
End Game in flight, `Arrows` pitch/yaw, `X`/`Z` throttle, `Space` fire,
`Ctrl+S` save, `F4`/`F11`/`Alt+Enter` fullscreen, `F10` remaster settings,
`F12` cycle scaling filter.

Headless & automated test options (supported on both hosts):

- `--headless`: run on a private desktop (Windows) or dummy SDL driver (Linux).
- `--mute` (or `PCRECOMP_MUTE=1` on Windows): silence audio output.
- `--watchdog S`: stop cleanly after `S` seconds.
- `--shot S FILE`: save a screenshot at second `S` (`.bmp` on Windows, `.ppm` on Linux).
- `--key VK@S[:MS]`: press (or hold for `MS` ms) virtual key `VK` at second `S`.
- `--type TEXT@S`: type characters at second `S` (e.g. cheat codes such as `STEROID`, `IMSTUCK`, `AUNTEM8`).
- `--cmd ID@S`: (Windows) post `WM_COMMAND` `ID` at second `S`.
- `--fake-pad S MS BUTTONS LX LY RX RY LT RT`: inject scripted gamepad input.
- `--windows`, `--trace`: (Linux) log window tree with shots / trace HLE calls.

### Windows controller regression check

The game resolves `joyGetPosEx` at `0x45BE30` and calls it at `0x45BFE8`.
The controller redirect supplies the same axes and buttons to that path
and to the `joyGetPos` fallback. From an x86 Visual Studio tools prompt
in a scratch directory, set `HB` to this checkout and `PCRECOMP` to the
toolkit, then run

```bat
cl /nologo /D_CRT_SECURE_NO_WARNINGS /DRECOMP_FLAT_MEMORY /DRECOMP_LOCAL_REGS ^
  /I"%HB%\src\runtime" /I"%PCRECOMP%\runtime" /I"%PCRECOMP%\runtime\native32" ^
  /I"%PCRECOMP%\runtime\recomp32" "%HB%\tools\test_pad.c" "%HB%\src\runtime\pad.c" ^
  winmm.lib user32.lib /Fe:pad-check.exe
pad-check.exe
```

## License

MIT for this repository's own code ([LICENSE](LICENSE)). Hellbender is
© 1996 Microsoft Corporation and Terminal Reality, Inc. None of its files,
and nothing generated from them, is in this repository.
