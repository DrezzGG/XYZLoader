# Drezz XYZLoader

**Author:** Drezz  
**Target:** GTA San Andreas Android v2.00 (AML, ARMv7 / 32-bit)

XYZLoader is a folder-based file replacement loader for the Android edition of GTA San Andreas.

## Current implementation

- Native AML plugin: `libxyzloader32.so` (`armeabi-v7a`).
- Recognizes the supported GTA SA Android v2.00 build before enabling version-specific hooks.
- Uses `NvFOpen` as the generic file-open interception point when the expected symbol is present.
- Builds a virtual-path index from enabled files in the mod directory and redirects matching read-only game file opens to the selected mod file.
- Supports path-based replacement for DFF, TXD, COL, IFP, IMG, DAT, IDE, IPL, CFG, RRR, GXT/FXT, FXP, PNG and other regular files.
- Includes extensionless Android audio assets when they are placed under an `audio/` path, including layouts that mirror `files/audio/`.
- Does not redirect write/append handles or native `.so` library loads.
- Keeps the existing PNG texture lookup integration through SAUtils.
- Preserves per-folder and per-file ON/OFF rules in `modloader.ini`.
- Rejects Windows `.dll` files; they are not Android native libraries.

**Runtime status:** the native library compiles and the stream hook is installed only if the expected `NvFOpen` symbol resolves on the supported game build. Actual in-game replacement still needs device testing. The stream hook is generic; individual formats are parsed by the game, not by XYZLoader.

## Folder layout

```
/storage/emulated/0/XYZLoader/
├── modloader.ini
├── modloader.log
└── modloader/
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
```

A mod folder name such as `carpack` is only a container. XYZLoader indexes path suffixes so `carpack/models/generic/car.dff` can match the game's `models/generic/car.dff` request.

## Configuration

The loader creates `/storage/emulated/0/XYZLoader/modloader.ini`. Example:

```ini
[XYZLoader]
LoaderDirectory = /storage/emulated/0/XYZLoader

[carpack] = on
-models/generic/car.dff = on

[texturepack] = on
-gta3.txd/Uncompressed32bpp/radar00.png = on
```

A folder entry toggles that mod folder. A file entry overrides its folder's setting. The `[carpack]` style entries remain the mod ON/OFF list; there is no `List Only` setting or `{Mod List}` marker.

## Build and testing

GitHub Actions builds and uploads the ARMv7 shared library. A successful build confirms compilation and ELF architecture only; it does not confirm that the game's file-open path is intercepted or that every asset format loads correctly in-game.

No game assets are included.
