# Roadmap

Full write-up: https://claude.ai/artifact/XkXbK9UrNit29Fabbq2o5U

| Phase | Goal | Exit criteria |
|---|---|---|
| 0. Setup | Repo, toolkit pin, build-from-ISO script, pinned `default.xbe` hash | Clean build of the runtime, XBE report (sections, kernel imports, XDK libraries) |
| 1. Lift and boot | Pipeline output links; indirect calls resolved; file paths mapped | Title screen and main menu with sound |
| 2. Renderer correctness | D3D8 to D3D11 path correct for menus, CAS, entrances, matches, FMVs | Full exhibition match and entrance with no visual errors at 640x480 |
| 3. Display and input | Internal res up to 4K, windowed/borderless, VSync, FPS counter, settings + overlay, 4 pads, keyboard P1 | 4-player match at 4K, stable 60 fps |
| 4. Widescreen | Hor+ projection, wider culling, HUD re-anchoring, entrance cameras | 16:9 matches and entrances with no pop-in or stretched HUD |
| 5. Scaling and sharpening | Smooth/Sharp/Nearest present filters; per-layer CAS (wrestlers, arena, HUD) via a layer ID target | Each layer's strength adjustable live |
| 6. Textures | Stable hashing, dump, PNG/DDS replacement with mips and cache | HD pack loads with no hitching |
| 7. Polish | Saves, audio, regression scripts, release of source + build script | Public release |

Toolkit: xboxrecomp pinned at v0.19.0 (`external/xboxrecomp`). Plan B: TGP482/XboxXBERecomp.
