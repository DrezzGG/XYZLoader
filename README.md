# Drezz XYZLoader

**Author:** Drezz  
**Credit:** ChatGPT Codex  
**Target:** GTA San Andreas Android (AML, 32-bit)

XYZLoader is a folder-based mod discovery project inspired by the workflow of ModLoader for GTA SA PC.

## Current v1 foundation

- Native library target: `libxyzloader32.so`
- Target ABI: `armeabi-v7a` (32-bit ARM)
- Config file: `DrezzXYZLoader.ini`
- Automatic recursive scanning (always on; no config switches)
- Folder ON/OFF rules
- Individual file ON/OFF rules; a file rule overrides its folder rule
- Optional `mod.ini` folder detection
- Duplicate basename conflict reporting
- Sorted relative paths for deterministic scan output

**Important:** this build discovers and reports candidate assets. It does not yet replace GTA assets or hook RenderWare/AML streaming. A successful compile does not prove in-game mod loading.

## Folder layout

```
/storage/emulated/0/XYZLoader/
├── DrezzXYZLoader.ini
├── pain/
│   ├── pain.dff
│   └── pain.txd
├── carpack/
│   └── car/
│       └── bmw.dff
└── standalone.dff
```

## Configuration example

Copy `DrezzXYZLoader.ini.example` to `/storage/emulated/0/XYZLoader/DrezzXYZLoader.ini`. The names `pain`, `carpack/car`, `bmw.dff`, and `standalone.dff` below are placeholders demonstrating syntax only; the scanner discovers the actual folders and supported files present in the selected directory.

```ini
; Drezz XYZLoader
; Author : Drezz
; Credit   : ChatGPT Codex

[pain] = 1
-pain.dff = 1
-pain.txd = 1

[carpack/car] = 1
-bmw.dff = 1

[Without folder] = 1
-standalone.dff = 1
```

Auto Scan and Recursive Scan are built in and are not config options. Set `ModDirectory = /your/path` only when using a different root folder.

## Build

GitHub Actions builds the 32-bit Android shared library with the Android NDK and uploads it as a workflow artifact.

## Roadmap

1. Scanner and config core (this stage).
2. Validate folder/file rules with test fixtures.
3. Confirm addon metadata behavior.
4. Integrate asset replacement using verified AML/RenderWare interfaces.
5. Test in GTA SA Android on supported game/AML versions.

No game assets are included.
