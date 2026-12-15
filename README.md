# WWE RAW 2 Recompiled

An unofficial native Windows port of **WWE RAW 2** (original Xbox, 2003), made by statically recompiling the game's executable to C with [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) [0.1.2]. No emulator runs at play time [0.1.2].

**This repository contains no game code or data.** You must provide your own copy of *WWE RAW 2* (Xbox) to supply the required game assets and `default.xbe` [0.1.2]. Never commit disc images, extracted files, `default.xbe`, or generated C source files in `src/recomp/gen/`.

## Planned features

- TBD

See [docs/ROADMAP.md](docs/ROADMAP.md) for the phased plan.

## Requirements (Windows)

- Windows 10/11
- Visual Studio 2022 with the C/C++ desktop workload
- Python 3.10+ (`pip install capstone`)
- CMake 3.20+
- [xdvdfs](https://github.com/antangelo/xdvdfs) on PATH (or pre-extracted `game_files/`) [0.1.3]
- *WWE RAW 2* (Xbox) game files or XISO image

## Build

```powershell
git clone --recurse-submodules <this repo>
cd raw2-reloaded
pwsh scripts/Build-From-Iso.ps1 -IsoPath "D:\(\path\to\your\WWE\) RAW 2.iso"
