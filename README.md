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

**Store incompressible raw** skips recompression for known formats. **Raw above**
sets the largest encoded size worth keeping as a percentage of the original.
Balanced and Fast extract use 95%, Small archive uses 98%. Unchecking the box
tries compression even for known formats. Failed or expanding blocks still
fall back to raw storage, and files over 2 GiB always stay raw.

For split files Amber tries to keep the whole file directly mappable when
the combined savings fall short. Pending compressed data is limited to 64 MiB
per archive. At the limit the writer commits the split layout and continues.

**Verify after compression** is off by default. When enabled, Amber closes the
partial archive and reads it back before publishing it. It compares all bytes
against the CRC32C computed during writing. Cancellation or a mismatch discards
the partial archive. Readback can hit the OS cache and cannot guarantee durable
storage after power loss.

Amber writes HBS 1.1 and reads 1.0 and 1.1. Version 1.1 protects the index,
stored blocks and complete payload with CRC32C. Older tools reject 1.1 archives.
Rebuild Amber against the updated Mango headers and library together.

Drop an `.hbs`, `.zip`, `.7z`, `.rar`, `.iso`, or other Mango container to enter decompress mode. HBS uses the fast block decoder. Other containers extract per file through the container index.

HBS 1.1 offers two verification modes.

- **Fast verify** checks the index, stored blocks and complete payload with CRC32C. Throughput counts archive bytes. No file contents are decoded. Damaged blocks appear in red on the block map. Every file that references a damaged block is marked **AT RISK**, including files sharing a block.
- **Full verify** also decodes the files and checks their available checksums. Throughput counts reconstructed bytes. Use this mode to test the decoder and file contents.

HBS 1.0 and other containers retain **Verify archive**. Files without a usable checksum are reported as skipped.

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

Sound starts on at 35% volume. Click **FX** below the drop instructions or in the header
or press **M** to mute or re-enable it. Drag the slider or scroll over it
to adjust volume. Idle startup is silent.

Folder and archive indexing use a paper rustle. LZMA, LZMA2, bzip2 and
PPMd8 use the heavy truck engine during compression. Other compressors
and extraction use the supercharged V8.

The engine and turbine follow measured throughput, independent of dial range.
Scanning, verification, completion, cancellation and errors have distinct cues.
Amber mixes recorded loops and a turbo release at 48 kHz mono.
It loads the clips when you first enable FX and falls back to synthesis if
the recordings are unavailable. The playback
layer uses AudioToolbox on macOS, WinMM on Windows and ALSA on Linux.
On Linux, install the ALSA development package before configuring for sound.
Without it, Amber still builds and runs silently.

### Optional music

Place one track in `data/audio/` as `elevator.ogg` (Vorbis), `elevator.mp3`
or `elevator.wav`. Amber checks in that order.

When a job's ETA stays above 40 seconds for three seconds, Amber fades in
the track and lowers the effects. The track loops until the ETA reaches
10 seconds, then fades out. Ending the job stops playback. The FX mute
and volume controls apply to both music and effects.

Audio is mixed at 48 kHz mono. A background thread decodes music into
a 128 KiB PCM ring buffer. The decoders are vendored in `external/` and
require no extra packages. License notices are in the individual files.

- [dr_mp3 and dr_wav](https://github.com/mackron/dr_libs/tree/dfbebc36e7a17a0f9511798c1bd77d96f0e74413)
- [stb_vorbis](https://github.com/nothings/stb/blob/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_vorbis.c)

### Recording credits

The CC0 vehicle recordings in `data/audio/` were trimmed, filtered and level matched.
The loop boundaries are crossfaded and the V8 loops compensate for the pitch
rise during the dyno pull. Source times below are in seconds before processing.

| Asset | Original recording | Source interval |
|---|---|---|
| engine-idle-loop.wav | readeonly, 186935, Engine idle loop | 0.16–4.95 |
| v8-supercharged-pull-loop.wav | ears68, 144455, Supercharged V8 dyno test | 6.45–9.95 |
| v8-high-revs-loop.wav | ears68, 144455, Supercharged V8 dyno test | 16.56–18.75 |
| v8-upper-whine-loop.wav | ears68, 144455, upper harmonics from the same run | 19.28–21.21 |
| turbo-spool-and-release.wav | ewanpenman11, 659544, Turbo spooling and blow off | 0.015–1.79 |
| truck-engine-heavy-loop.wav | qubodup, 187564, Truck engine idle loops | 23.75–30.50 |

The indexing loop `indexing-rapina-loop.wav` uses 0.05–8.25 seconds of
the supplied `repina.wav` recording.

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
