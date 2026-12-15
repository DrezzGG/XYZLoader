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
- Loader location is configurable through `[XYZLoader]` / `LoaderDirectory`.
- The loader folder name remains fixed as `XYZLoader`.
- Automatic recursive scanning (always on; no config switches)
- Folder ON/OFF rules
- Individual file ON/OFF rules; a file rule overrides its folder rule
- Optional `mod.ini` folder detection
- Duplicate basename conflict reporting
- Sorted relative paths for deterministic scan output

**Important:** this build discovers and reports candidate assets. It does not yet replace GTA assets or hook RenderWare/AML streaming. A successful compile does not prove in-game mod loading.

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

1. Scanner and config core (this stage).
2. Validate folder/file rules with test fixtures.
3. Confirm addon metadata behavior.
4. Integrate asset replacement using verified AML/RenderWare interfaces.
5. Test in GTA SA Android on supported game/AML versions.

No game assets are included.
