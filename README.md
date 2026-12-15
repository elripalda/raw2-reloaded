# WWE RAW 2 Recompiled

An unofficial native Windows port of **WWE RAW 2** (original Xbox, 2003), made by statically recompiling the game's executable to C with [xboxrecomp](https://github.com/sp00nznet/xboxrecomp). No emulator runs at play time.

**This repository contains no game code or data.** You must provide your own copy of *WWE RAW 2* (Xbox) to supply the required game assets and `default.xbe`. Never commit disc images, extracted files, `default.xbe`, or generated C source files in `src/recomp/gen/`.

## Planned features

- TBD

See [docs/ROADMAP.md](docs/ROADMAP.md) for the phased plan.

## Requirements (Windows)

- Windows 10/11
- Visual Studio 2022 or 2026 with the C/C++ desktop workload
- Python 3.10+ (`pip install capstone`)
- CMake 3.20+ (4.2+ for Visual Studio 2026)
- [xdvdfs](https://github.com/antangelo/xdvdfs) on PATH (or pre-extracted `game_files/`)
- *WWE RAW 2* (Xbox) game files or XISO image

## Build

```powershell
git clone --recurse-submodules <this repo>
cd raw2-reloaded
pwsh scripts/Build-From-Iso.ps1 -IsoPath "D:\path\to\your\WWE RAW 2.iso"
```

## License

MIT for this repository's own code. xboxrecomp, SDL (zlib) and their dependencies keep their own licenses. WWE RAW 2 and all of its content belong to their owners; this project is not affiliated with or endorsed by them.
