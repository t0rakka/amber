# Amber

HBS archive tool built on [MANGO](https://github.com/t0rakka/mango) and [Iris](https://github.com/t0rakka/iris). Amber creates, inspects, verifies, and extracts `.hbs` archives — the same container `mango-compress` and `mango-decompress` write and read.

HBS is a block container over Mango's filesystem (`Path` + `File`). Large files split into 4 MB macro-blocks that compress and decompress in parallel. Files smaller than 64 KB fuse into 2 MB blocks. The mapper keeps a decompressed-block cache so archives can be browsed without extracting.

## Usage

```bash
./build/amber
./build/amber ~/data/photos
./build/amber ~/data/photos.hbs
```

Drop a folder or files onto the window to compress. Choose an intent (balanced, fast extract, small archive, store only), then method and level. During compression the window shows worker activity, block progress, small-file fusion fill, live ratio, speed, ETA, and statistics.

Drop an `.hbs`, `.zip`, `.7z`, `.rar`, `.iso`, or other Mango container to enter decompress mode. HBS uses the fast block decoder. Other containers extract per file through the container index. **Verify archive** checks available checksums. Files without a usable checksum are reported as skipped.

Compression, extraction and verification leave a report on screen. Press Enter or Esc to dismiss it. After extraction or verification this returns to the archive contents, where individual results are shown. Existing output names are preserved by choosing a numbered archive or extraction folder.

The live dial shows processed input in MiB/s over roughly the last 320 ms.
Its scale expands automatically. The cyan marker records the peak and the
outer ring tracks overall completion. The report holds the average speed.
Block lanes illustrate recent size ratios, reversing the transformation
during extraction. The strips below show active task slots and the latest
state in each region of the block layout. Containers without block callbacks
use file-level progress.

Formats stored without recompression live in `source/engine/formats.hpp`.

The archive reader and writer are a part of Mango (`mango/filesystem/hbs.hpp`), shared with `mango-compress` and `mango-decompress`. `source/engine/compress.cpp` and `extract.cpp` forward their progress to the UI.

## Sound

Click **FX OFF** in the top right or press **M** to enable sound. Drag the
slider or scroll over the controls to set volume. Press **M** again to mute.
Sound starts off each launch. Enabling it plays a short confirmation tone.

The engine and turbine follow measured throughput, independent of dial range.
Scanning, verification, completion, cancellation and errors have distinct cues.
Amber synthesizes mono PCM at 48 kHz without recorded samples. The playback
layer uses AudioToolbox on macOS, WinMM on Windows and ALSA on Linux.
On Linux, install the ALSA development package before configuring for sound.
Without it, Amber still builds and runs silently.

## Building

Same layout as iFap: CMake presets, Ninja, installed Mango and Iris.

```bash
cmake --preset default
cmake --build --preset default
./build/amber
```

Windows (vcpkg):

```powershell
cmake --preset vcpkg
cmake --build --preset vcpkg
```

Assets load from `../data/` relative to the binary, or from `amber.hbs` beside the executable.
