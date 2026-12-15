# Drezz XYZLoader

**Author:** Drezz  
**Target:** GTA San Andreas Android v2.00 (AML, ARMv7 / 32-bit)

XYZLoader is a folder-based file replacement loader for the Android edition of GTA San Andreas.

## Current implementation

- Native AML plugin: `libxyzloader32.so` (`armeabi-v7a`).
- Checks the supported GTA SA Android v2.00 build before attempting version-specific hooks.
- Attempts to use `NvFOpen` as a generic file-open interception point when the expected symbol resolves and the AML hook succeeds.
- Builds a virtual-path index from enabled files in the mod directory.
- Catalogs DFF, TXD, COL, IFP, IMG, DAT, IDE, IPL, CFG, RRR, GXT/FXT, FXP, PNG and regular files.
- Includes extensionless Android audio assets placed under an `audio/` path.
- Does not redirect write/append handles or native `.so` library loads.
- Keeps the existing PNG texture lookup integration through SAUtils.
- Supports ON/OFF for root-level files, folders, and individual files; file switches override their folder or root-level switch.
- Rejects Windows `.dll` files; they are not Android native libraries.

**Runtime status:** a successful native build confirms compilation and ELF architecture only. It does not prove that the game hook or each replacement format works in-game. Actual replacement still requires device testing.

## Folder layout

```
/storage/emulated/0/XYZLoader/
├── modloader.ini
├── modloader.log
├── handling.cfg
├── carpack/
│   ├── models/
│   │   └── generic/
│   │       └── car.dff
│   └── audio/
│       └── ...
└── texturepack/
    └── gta3.txd/
        └── Uncompressed32bpp/
            └── radar00.png

<Game data directory>/
└── configs/
    └── DrezzXYZLoader.ini
```

**XYZLoader stays at** `/storage/emulated/0/XYZLoader/`. The mod folders, `modloader.ini`, and `modloader.log` all sit directly in this directory; no nested `modloader/` directory is created.

## Configuration

`configs/DrezzXYZLoader.ini` contains loader-wide settings only:

```ini
[XYZLoader]
LoaderDirectory = /storage/emulated/0/XYZLoader
```

`/storage/emulated/0/XYZLoader/modloader.ini` contains only mod ON/OFF switches:

```ini
[carpack] = on
[weapon] = off
[texturepack] = on
```

Each entry controls the entire matching top-level mod folder directly inside `XYZLoader/`. Nested asset folders and individual files do not get separate switches.

When migrating an older configuration, existing mod switches are read from `DrezzXYZLoader.ini`, copied into `modloader.ini`, and removed from the old file. The `DrezzXYZLoader.ini` file itself is kept.

## Build and testing

GitHub Actions builds and uploads the ARMv7 shared library. A successful build confirms compilation and ELF architecture only; it does not confirm that the game's file-open path is intercepted or that every asset format loads correctly in-game.

No game assets are included.
