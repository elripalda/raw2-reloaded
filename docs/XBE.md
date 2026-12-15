# Supported executable

Metadata of the one `default.xbe` this project targets, from `tools.xbe_parser`. No game code or data is stored in this repo.

- Title: WWE RAW2, title ID 0x5451000D, North America, retail version 1, built 2003-08-06
- SHA-256: `c0c2dafef57b43e5e832cf6279a482b59aa6fe1fb76199d10d5ccb3188a197f9` (2,596,864 bytes)
- Base 0x00010000, entry point 0x0014BF5D, image size 0x0050ACE0
- Kernel thunk table 0x00239BA0, 121 kernel imports
- XDK 1.0.5233: XAPILIB, D3D8, D3DX8, XGRAPHC, DSOUND, XBOXKRNL, XMV, LIBCPMT, LIBCMT

| Section | VA | Virtual size | Notes |
|---|---|---|---|
| .text | 0x00011000 | 0x0018F4DC | Game code and CRT |
| D3D | 0x001A04E0 | 0x00012AB8 | XDK Direct3D 8 |
| D3DX | 0x001B2FA0 | 0x0001DBD8 | XDK D3DX8 |
| XGRPH | 0x001D0B80 | 0x00001E58 | XGraphics (swizzle helpers) |
| DSOUND | 0x001D29E0 | 0x0001E67C | XDK DirectSound |
| WMADEC | 0x001F1060 | 0x0001941C | WMA decoder |
| XMV | 0x0020A480 | 0x00027E94 | XMV video player (FMV / entrance videos) |
| XPP | 0x00232320 | 0x00007880 | USB peripherals (pads) |
| .rdata | 0x00239BA0 | 0x000246D8 | |
| .data | 0x0025E280 | 0x002B1DDC | |
| DOLBY | 0x00510060 | 0x00007180 | Dolby audio (likely the AC-3 DSP code) |
| $$XTIMAGE | 0x005171E0 | 0x00002800 | Title image |
| $$XSIMAGE | 0x005199E0 | 0x00001000 | Save image |
| .XTLID | 0x0051A9E0 | 0x000002F0 | |

Phase 1 notes:
- The XDK code lives in its own sections, so the pipeline needs `--extra-sections` (or runtime replacement of D3D/DSOUND/XPP) rather than `--text-only` alone.
- Videos use XMV, not WMV: xboxrecomp's `tools/xmv` and runtime video path are what to check first.
- Middleware is unknown yet. Middleware such as RenderWare links into .text, not its own section, so func_id in Phase 1 has to tell us.
