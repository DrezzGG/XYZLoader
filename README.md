# Drezz XYZLoader

**Author:** Drezz  
**Credits:** Open-source Android/AML community, RenderWare research contributors, ChatGPT (development assistance), GitHub  
**Target:** GTA San Andreas Android (AML, 32-bit)

XYZLoader is a folder-based mod discovery and configuration project inspired by the workflow of ModLoader for GTA SA PC.

## v1 foundation status

This branch establishes the native Android build scaffold and initial filesystem scanner:

- Native shared library target: `libxyzloader32.so`
- Initial target ABI: `armeabi-v7a` (32-bit ARM)
- Configuration filename: `DrezzXYZLoader.ini`
- Custom mod directory
- Automatic recursive directory discovery (built in; no config toggles)
- Candidate asset logging for DFF, TXD, COL, IFP and selected data/config files

**Important:** This foundation build only discovers and logs candidate files. It does not yet replace GTA assets, hook RenderWare/streaming, apply folder/file ON/OFF rules, or guarantee compatibility with every AML/game version. A successful native compile is not proof that mods load in-game.

## Directory layout

```
/storage/emulated/0/XYZLoader/
├── DrezzXYZLoader.ini
├── pain/
│   ├── pain.dff
│   └── pain.txd
└── carpack/
    └── car/
        └── bmw.dff
```

## Configuration

Copy `DrezzXYZLoader.ini.example` to `/storage/emulated/0/XYZLoader/DrezzXYZLoader.ini`.

```ini
[General]
AutoScan = 1
RecursiveScan = 1
ModDirectory = /storage/emulated/0/XYZLoader
```

Folder and per-file ON/OFF rules and addon metadata (`mod.ini`) are planned for the next stage.

## Build

Use Android NDK with CMake. Configure ABI `armeabi-v7a` and build target `xyzloader32`. The output shared library is named `libxyzloader32.so`.

## Roadmap

1. Complete and test scanner/config parser.
2. Implement folder and individual-file enable/disable precedence.
3. Define addon metadata format (`mod.ini`).
4. Integrate asset replacement through verified AML/RenderWare hooks.
5. Add conflict reporting, safe fallback, and in-game validation.

No game files are bundled. Use mods only when you have the right to use them.
