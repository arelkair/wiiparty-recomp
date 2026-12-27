# Wii Party Recomp

Static recompilation of Wii Party for native PC.

[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20%C2%B7%20x64-0078D4)](https://github.com/arelkair/wiiparty-recomp/releases/latest) [![Linux](https://img.shields.io/badge/Linux-x64%20%C2%B7%20Experimental-E9B53B)](https://github.com/arelkair/wiiparty-recomp/releases/latest) [![PowerPC](https://img.shields.io/badge/PowerPC-Static%20Recompilation-E8860B)](#overview) [![Release](https://badgen.net/github/release/arelkair/wiiparty-recomp?label=Release&color=7B4FE0)](https://github.com/arelkair/wiiparty-recomp/releases/latest) [![Downloads](https://badgen.net/github/assets-dl/arelkair/wiiparty-recomp/total?label=Downloads&color=17A2B8)](https://github.com/arelkair/wiiparty-recomp/releases) [![Status](https://img.shields.io/badge/Status-Alpha-C0392B)](#current-state--metrics) [![License](https://img.shields.io/badge/License-GPLv3-2EA44F)](https://github.com/arelkair/wiiparty-recomp?tab=GPL-3.0-1-ov-file) [![macOS](https://img.shields.io/badge/macOS-Planned-8E8E93)](https://github.com/arelkair/wiiparty-recomp#platforms) [![Linux ARM64](https://img.shields.io/badge/Linux-ARM64%20%C2%B7%20Planned-8E8E93)](https://github.com/arelkair/wiiparty-recomp#platforms) [![CI](https://github.com/arelkair/wiiparty-recomp/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/arelkair/wiiparty-recomp/actions/workflows/ci.yml)

<a href="https://recomplauncher.com/game/wiiparty-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

> [!IMPORTANT]
> This repository and its releases contain no Nintendo code, no game assets and no game files. You need your own legally obtained copy of the Europe (SUPP01) or USA (SUPE01) disc; Japan (SUPJ01) is experimental. The launcher only downloads the build tools, the translation runs on your PC against your own disc, and nothing from the game is ever uploaded. The repository does hold analysis tables (function addresses and names) that the translator needs; they contain no game code.

> [!NOTE]
> **Project Status:** Alpha. The game boots, reaches every menu and plays complete Board Game Island sessions and every Free Play minigame. Progress is estimated at **93%** overall.

![Project progress](docs/progress.svg)

**[Download the latest build](https://github.com/arelkair/wiiparty-recomp/releases)** · Windows 10 and 11 (64-bit) · Linux x86_64 (experimental)

## Overview

Wii Party Recomp translates the game's PowerPC code into C++ and compiles it into a native Windows or Linux program. The game and Nintendo SDK code run translated; only what depends on the console hardware is replaced, and the hardware itself (GPU, DSP audio, Bluetooth, IOS, disc and NAND) is reimplemented underneath. The game's own audio microcode is recompiled too.

No game files are distributed. The launcher builds the game on your PC from your own copy of the disc.

## Current State & Metrics

On the development PC (Ryzen 5 7600X, Radeon RX 9070) the game holds **60 fps** (PAL60) at the default resolution, using about 1.5 CPU threads and about 600 MB of RAM. Internal resolution can be scaled up to 6x on faster GPUs, and other PCs may be slower; see Known Limitations.

Tracked in `games/wiiparty/analysis/progress.csv`:

| Component | Progress | Basis |
| :--- | :--- | :--- |
| **Recompilation Toolchain** | **100%** | The DOL and all 115 REL modules translate and build; 4,152 tests check 180 instruction kinds against an independent model (all kinds the game uses except unconditional branches and runtime-handled system instructions). |
| **System Runtime** | **100%** | OS, threads, interrupts, IPC, DVD, NAND, Bluetooth, the EXI bus, the SI ports, the GPU command FIFO and the pixel engine interrupts work, with no known unemulated parts. |
| **Graphics (GX to Direct3D 11 and OpenGL)** | **100%** | Direct3D 11 on Windows and OpenGL 4.1 on Linux; menus, text, 3D models, lit Miis, TEV, indirect textures, fog and EFB copies; no known fault in any minigame. |
| **Audio Pipeline** | **100%** | Recompiled AX microcode; its output matches Dolphin's sample for sample on the title music; Wii Remote speaker sound is played. |
| **Game Flow** | **90%** | A full 17-round Board Game Island game; every Free Play minigame played by hand, all 79 without faults. |
| **Input System** | **80%** | Emulated Wii Remote over emulated Bluetooth; keyboard, mouse, up to four gamepads and real Wii Remotes; optional controls window and PC-key icons on the instruction screens. |
| **PC Features** | **80%** | Single-file launcher, Mii file loading, in-game options menu (Esc or F10), key bindings, controls window, save backups, custom textures, Discord Rich Presence; ultrawide is still planned. |

### Known Limitations

- The modes other than Board Game Island and Free Play have been tried but not played through in full.
- Real Wii Remotes paired with the PC are used by the game, but pointing with a physical sensor bar has not been tested.
- Some PCs reach less than 60 fps on the Board Game Island and in minigames; performance work is in progress.
- Online play is not part of the project. Wii Party has no official online mode, and adding native online play to the recomp would require rewriting the game flow and lockstep networking, which is out of scope. The hidden **Online play** switch in launcher Settings exposes unfinished experimental LAN rooms, not a supported online mode.
- The launcher is not code-signed, so Windows Defender may flag it as a false positive. Every release lists its SHA-256 on GitHub, and the source code of the launcher is in this repository.

## Installing

1. Download `wiipartyrecomp-launcher.exe` from the [releases page](https://github.com/arelkair/wiiparty-recomp/releases) (the newest one is at the top). It is the only file you need.
2. Open it, check the install folder, choose your own copy of Wii Party (`.iso`, `.wbfs`, `.rvz`, `.ciso`, `.wia` or `.gcm`) and press **Install**.
3. When it finishes, press **Play**.

> [!WARNING]
> Windows Defender may flag the launcher as a false positive, because it is not code-signed. Compare the file with the SHA-256 listed on the release, and add an exclusion for the install folder instead of turning the antivirus off. The full source code of the launcher is in this repository.

> [!TIP]
> Press Esc or F10 while you play to open the options menu: internal resolution, full screen, key bindings, custom textures and Discord Rich Presence (on by default, and it can be turned off there). The Controls page of the launcher shows the PC key of every button.

On Windows the launcher downloads any missing build tools from their official sites and checks each one against its published SHA-256. On Linux it downloads nodtool, and CMake fetches and builds SDL3 when the system has no SDL3 development package. No game data is downloaded or uploaded. The launcher checks GitHub for updates (unless offline mode or update checks are off), and Discord Rich Presence is on by default and can be turned off.

**Verify your download:** every release lists the SHA-256 of each file next to it, and from v0.1.23-alpha it also carries `SHA256SUMS.txt`. In PowerShell, `Get-FileHash wiipartyrecomp-launcher.exe` prints the hash to compare; on Linux, `sha256sum -c SHA256SUMS.txt` checks every file that is in the same folder.

**Without internet (Windows):** download `wiipartyrecomp-offline-windows.zip` from the same release instead, unzip it and open the launcher inside. It carries every build tool (about 185 MB), so the install never connects. Turn on **Offline mode** in Settings and the launcher also stops checking for updates. The source code of the GPL tools in that pack is published next to it as `wiipartyrecomp-sources.zip`.

| Requirement | |
| :--- | :--- |
| System | Windows 10 or 11, 64-bit |
| Processor | 4 cores, Intel Core i5-7500 / AMD Ryzen 3 1200 or better; 6 cores (Intel Core i5-10400 / AMD Ryzen 5 3600) recommended |
| Graphics | Dedicated Direct3D 11 (Windows) or OpenGL 4.1 (Linux) GPU, NVIDIA GeForce GTX 1650 / AMD Radeon RX 570 or better; integrated graphics not recommended. Recommended: NVIDIA GeForce GTX 1660 Super / AMD Radeon RX 5600 XT or better |
| Free space | About 5 GB |
| Memory | 4 GB minimum, 8 GB or more recommended for the build |
| Build time | About 10 minutes on a 6-core processor; longer on slower machines |

### Linux (experimental)

1. Install the build tools with your package manager:
   - Debian and Ubuntu: `sudo apt install g++ cmake ninja-build python3 curl libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev libpulse-dev libasound2-dev libudev-dev libdbus-1-dev`
   - Fedora: `sudo dnf install gcc-c++ cmake ninja-build python3 curl libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXi-devel libXScrnSaver-devel libXtst-devel libxkbcommon-devel wayland-devel wayland-protocols-devel libdecor-devel mesa-libEGL-devel mesa-libGL-devel pulseaudio-libs-devel alsa-lib-devel systemd-devel dbus-devel`
   - Arch: `sudo pacman -S --needed gcc cmake ninja python curl sdl3`
2. Download `wiipartyrecomp-launcher-x86_64.AppImage`, make it executable (`chmod +x wiipartyrecomp-launcher-x86_64.AppImage`, or Properties > Permissions in your file manager) and open it.
3. Choose your disc and press **Install**, then **Play**. The launcher downloads nodtool, and CMake downloads and builds SDL3 when your system does not provide it; the game is installed in `~/.local/share/WiiPartyRecomp`.

The launcher needs glibc 2.30 or newer (Ubuntu 20.04, Debian 11, Fedora 32 or later; the AppImage is built on Debian 11), the build needs GCC 10 or newer, and the game needs OpenGL 4.1. The Linux version has been tested on Ubuntu 24.04 under WSL and reported working on CachyOS; reports from other distributions, desktops and graphics cards are very welcome.

The build runs once, at low priority, with as many parallel jobs as your memory allows. Updating to a newer launcher rebuilds the game and keeps your saves and settings.

## Controls

Every key can be changed on the launcher's **Controls** page or in `games/wiiparty/settings.ini`. Up to four gamepads act as Wii Remotes 1 to 4, with gyroscope pointer, motion, rumble and player lights.

| Wii Remote | Keyboard and mouse |
| :--- | :--- |
| Pointer | Mouse |
| A / B | Left click, Enter or Space / Right click or Backspace |
| 1 / 2 | 1 / 2 |
| + / - / HOME | Plus / Minus / H |
| D-pad | Arrow keys, W A S D |
| Shake | Middle click or Left Shift |
| Swing up / down | Mouse wheel, T / G |
| Tilt | Q, E, R, F |
| Upright or sideways grip | Tab |

| PC key | Action |
| :--- | :--- |
| F9 | Screenshot to the `screenshots` folder |
| Esc or F10 | Options menu over the game |
| F11 | Full screen |
| F12 | Frame capture for debugging |

## Roadmap

| Stage | When it is reached |
| :--- | :--- |
| **Alpha** (current) | The game runs from start to finish, with known bugs and features still missing. |
| **Beta** | No known crashes; the install works on several different PCs; every Free Play minigame has been confirmed working on current builds; and players have reported every other mode as working or with only documented limitations. |
| **1.0** | No known bugs, overall progress around 95%, and a period of use by players without serious problems. |

**Help us test.** The minigames were all played in September on early builds, and the project changes quickly. If you play, please tell us how a minigame or a mode worked, even when everything was fine, with the [minigame report](https://github.com/arelkair/wiiparty-recomp/issues/new?template=minigame_report.yml). For crashes, slowdowns and visual problems use the [bug report](https://github.com/arelkair/wiiparty-recomp/issues/new?template=bug_report.yml) and attach `logs/game.log`.

The project's scope is the original game, faithful and optimized. This is a 1:1 recompilation: it does not plan an online mode.

### Planned features

| Feature | Notes |
| :--- | :--- |
| **Ultrawide support** | Wider-than-16:9 windows without stretching the picture. Not started. |

The launcher has a Miis page that links an online Mii editor and loads the Wii Mii files made with it (.mii files or a Wii Mii database) into the console Miis the game lists, up to 100. A Mii editor of its own is not planned.

### Disc versions

> [!NOTE]
> The launcher reads the disc's main executable before it translates anything. If it is not one of the versions below, it stops at once with a message and changes nothing.

| Version | Status |
| :--- | :--- |
| Europe (SUPP01) | Supported; the version the game was developed against. |
| USA (SUPE01) | Supported; its executable is identical to the European one. |
| Japan (SUPJ01) | Experimental. It starts and runs the menus at 60 fps in Japanese; the minigames and the board games have not been played through. Reports are welcome. |
| Korea | Not supported yet. The launcher stops with a message when the disc has a different executable. |

### Platforms

- **Windows 10 and 11:** supported.
- **Linux:** experimental. The launcher is an AppImage and the game plays with an OpenGL renderer, keyboard, mouse, audio, the Esc or F10 menu and custom texture packs (tested on Ubuntu 24.04 under WSL and reported working on CachyOS; gamepad support is built in but not yet tested there). **Help wanted:** Linux testers with different GPUs and desktops, please open an issue.
- **macOS:** planned after Linux. **Help wanted:** if you have a Mac and would like to test builds in the future, please open an issue.
- **Linux ARM64:** planned. The game is built for x86_64 today.

## Repository Layout

```
├── engine/             # Core reusable Wii engine
├── recompiler/         # PowerPC & DSP static recompilation pipelines
├── games/wiiparty/     # Wii Party configuration and analysis
├── launcher/           # Installer and settings (SDL3 + Dear ImGui)
├── tools/              # Developer scripts
├── tests/              # Test suites
└── docs/               # Technical notes and progress
```

## Building from Source

Requirements: Python 3.11+, CMake 3.20+, Ninja, a MinGW-w64 GCC 13+ and [nodtool](https://github.com/encounter/nod).

```bash
nodtool extract games/wiiparty/disc/wiiparty.rvz games/wiiparty/extracted
python tools/fetch_sdl.py
python recompiler/unpack_rels.py
python recompiler/recomp.py
python recompiler/recomp_rel.py --all
python recompiler/recomp.py
python recompiler/dsp/recomp_dsp.py
cmake -S . -B build/out -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/out --target wiiparty
./build/out/wiiparty
```

The second `python recompiler/recomp.py` run re-lifts the main executable with the DOL call targets that `recomp_rel.py` wrote to `build/wiiparty/symbols/module_targets.csv`, so the modules' calls into the main executable become direct.

The launcher builds with the same compiler; CMake downloads its libraries:

```bash
cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/launcher
```

Technical notes and the history of every change are in `docs/DECOMP_PROGRESS.md`. See `CONTRIBUTING.md` before opening a pull request.

## Legal & Licensing

Independent project not affiliated with or endorsed by Nintendo. Users must supply their own legally obtained game files.

Copyright (C) 2026 Arel Kair and the Wii Party Recomp contributors.

Licensed under the GPL-3.0-or-later. Third-party code and libraries are listed in `THIRD_PARTY_NOTICES.md`. If you copy, modify or redistribute this project, the license requires you to keep this copyright notice and the license text, to state your changes, and to publish your source code under the same license. The original project is at https://github.com/arelkair/wiiparty-recomp.
