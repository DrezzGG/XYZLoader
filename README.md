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
- Expanded asset catalog: DFF, TXD, PNG, COL, IFP, DAT, IDE, IPL, CFG, IMG, RRR, GXT, FXT, FXP and Android `.so` candidates
- Mod-provided IMG v1/v2 archive directory indexing in addition to game IMG indexing
- Deterministic virtual-path conflict catalog for duplicate mod assets
- Windows `.dll` files are explicitly rejected because Windows binaries cannot be loaded by Android
- Folder ON/OFF rules
- Individual file ON/OFF rules; a file rule overrides its folder rule
- Optional `mod.ini` folder detection
- Duplicate basename conflict reporting
- Sorted relative paths for deterministic scan output
- PNG container validation (IHDR fields, IDAT, IEND and chunk bounds)
- Actual PNG decoding to 8-bit RGBA pixels using vendored stb_image
- PNG overrides registered by TXD dictionary and texture basename; ambiguous basenames across dictionaries are skipped
- Runtime texture lookup integration through SAUtils `AddTextureLookupListener` and `LoadRwTextureFromPNG` (SAUtils 1.4+ dependency)
- PNG-to-TXD texture-name mapping for layouts such as `<mod>/gta3.txd/Uncompressed32bpp/radar00.png`
- Config output omits empty folders and includes only folders containing discovered assets or their parent folders

**Important:** this build validates and decodes enabled PNG files, then registers unique texture basenames with SAUtils. On a matching game texture lookup, SAUtils creates the RenderWare texture from the PNG file and XYZLoader returns it as the replacement. The integration depends on SAUtils 1.4+ being installed and the texture lookup callback being reached by the game. The expanded asset catalog and IMG indexing are discovery/indexing infrastructure; they do not yet replace DFF/COL/IFP/data/audio files in the game. A successful compile does not prove in-game replacement.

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
2. PNG validation, RGBA8 decoding, and TXD/texture-name mapping.
3. SAUtils texture lookup listener and RenderWare PNG creation integration (current stage).
4. Port the Android Mod Loader file funnel and streaming hooks to GTA SA Android v2.00 ARMv7 (the upstream Android port currently targets 2.11 ARM64 and cannot be copied directly).
5. Connect the asset catalog to the v2.00 ARMv7 file-open/stream hooks for DFF, TXD, COL, IFP, IMG and texture loading.
6. After PNG works in-game, implement Android-relevant DFF/TXD/COL/IFP and IMG streaming replacement. SCM and desktop-oriented WAV/MP3/OSW formats are intentionally excluded from the Android target.

No game assets are included.
