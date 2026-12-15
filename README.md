# Drezz XYZLoader

**Author:** Drezz  
**Credit:** ChatGPT Codex  
**Target:** GTA San Andreas Android (AML, 32-bit)

XYZLoader is a folder-based mod discovery project inspired by the workflow of ModLoader for GTA SA PC.

## Current v1 foundation

- Native library target: `libxyzloader32.so`
- Target ABI: `armeabi-v7a` (32-bit ARM)
- Config file: `<game directory>/configs/DrezzXYZLoader.ini`
- The game directory is obtained from AML; no manual game-directory entry is required.
- Startup checks the `libGTASA.so` build marker and recognizes GTA SA Android v2.00 (32-bit); version-specific runtime hooks are disabled for unrecognized builds.
- Loader location is configurable through `[XYZLoader]` / `LoaderDirectory`.
- The loader folder name remains fixed as `XYZLoader`.
- Automatic recursive scanning (always on; no config switches)
- Folder ON/OFF rules
- Individual file ON/OFF rules; a file rule overrides its folder rule
- Optional `mod.ini` folder detection
- Duplicate basename conflict reporting
- Sorted relative paths for deterministic scan output
- PNG container validation (IHDR fields, IDAT, IEND and chunk bounds)
- Actual PNG decoding to 8-bit RGBA pixels using vendored stb_image
- Decoded RGBA pixels retained in a deterministic runtime cache (32 MiB cap; first sorted path wins on duplicate targets)
- PNG-to-TXD texture-name mapping for layouts such as `<mod>/gta3.txd/Uncompressed32bpp/radar00.png`
- Config output omits empty folders and includes only folders containing discovered assets or their parent folders

**Important:** this build validates and decodes PNG files, then retains enabled TXD/texture overrides in a bounded runtime RGBA cache. It does not yet return/upload those pixels through the game's live RenderWare texture lookup. Runtime replacement still requires the verified v2.00 lookup hook and a safe RenderWare raster/texture creation path. A successful compile does not prove in-game mod loading.

## Folder layout

```
<game directory>/
└── configs/
    └── DrezzXYZLoader.ini

/storage/emulated/0/
└── XYZLoader/
    ├── pain/
    │   ├── pain.dff
    │   └── pain.txd
    ├── carpack/
    │   └── car/
    │       └── bmw.dff
    └── standalone.dff
```

## Configuration example

The plugin creates the config file automatically at `<game directory>/configs/DrezzXYZLoader.ini`. AML supplies the active game's files directory, so the user does not need to enter the game directory manually.

```ini
; Drezz XYZLoader
; Author : Drezz
; Credit   : ChatGPT Codex

[XYZLoader]
LoaderDirectory = /storage/emulated/0/XYZLoader

{Mod List}

[Without folder] = 1
-standalone.dff = 1

[pain] = 1
-pain.dff = 1
-pain.txd = 1

[carpack/car] = 1
-bmw.dff = 1
```

`LoaderDirectory` sets the parent path for the loader. The loader appends the fixed folder name `XYZLoader` when needed. Folder and file entries are generated dynamically from installed assets; example names above are placeholders only.

Auto Scan and Recursive Scan are built in and are not config options.

## Build

GitHub Actions builds the 32-bit Android shared library with the Android NDK and uploads it as a workflow artifact.

## Roadmap

1. Scanner and compact config generation.
2. PNG validation, RGBA8 decoding, and bounded runtime pixel cache (current stage).
3. Connect the cache to the v2.00 RenderWare texture lookup and texture creation path.
4. Test PNG replacement in GTA SA Android on the supported game/AML version.
5. Continue with TXD, DFF, and other asset replacement.

No game assets are included.
