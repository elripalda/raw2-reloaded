# WWE RAW 2 Recompiled

An unofficial native Windows port of **WWE RAW 2** (original Xbox, 2003), made by statically recompiling the game's executable to C with [xboxrecomp](https://github.com/sp00nznet/xboxrecomp). No emulator runs at play time.

**This repository contains no game code or data.** You build it from your own legally dumped retail disc. Never commit the disc image, extracted files, `default.xbe`, or anything in `src/recomp/gen/`.

## Planned features

- Direct3D 11 rendering up to 4K
- 16:9 widescreen matches and entrances
- Windowed and borderless fullscreen
- Custom resolution, VSync and FPS counter
- Separate sharpening for wrestlers, arenas and HUD
- Smooth, Sharp and Nearest scaling
- Up to 4 Xbox-style controllers, keyboard for Player 1
- In-game texture dumping and HD PNG/DDS replacement

See [docs/ROADMAP.md](docs/ROADMAP.md) for the phased plan.

## Requirements (Windows)

- Windows 10/11
- Visual Studio 2022 with the C/C++ desktop workload
- Python 3.10+ (`pip install capstone`)
- CMake 3.20+
- [xdvdfs](https://github.com/antangelo/xdvdfs) on PATH
- Your own WWE RAW 2 disc image

## Build

```powershell
git clone --recurse-submodules <this repo>
cd raw2-reloaded
pwsh scripts/Build-From-Iso.ps1 -IsoPath "D:\path\to\your\WWE RAW 2.iso"
```

The script unpacks your disc to `game_files/`, checks the `default.xbe` hash, runs the recompiler pipeline into `src/recomp/gen/`, and builds with CMake.

## Status

Phase 0 (setup). Supported build: North American retail, `default.xbe` SHA-256 `c0c2dafef57b43e5e832cf6279a482b59aa6fe1fb76199d10d5ccb3188a197f9`. The full disc unpacks to about 7 GB, so keep that much free.

## License

MIT for this repository's own code. xboxrecomp and its dependencies keep their own licenses. WWE RAW 2 and all of its content belong to their owners; this project is not affiliated with or endorsed by them.
