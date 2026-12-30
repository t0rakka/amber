# Amber

[Build from source](#building)

Amber creates, inspects, verifies and extracts HBS, ZIP and 7z archives using [Mango](https://github.com/t0rakka/mango) and [Iris](https://github.com/t0rakka/iris).

HBS is a block container over Mango's filesystem (`Path` + `File`). Large files split into 4 MB macro-blocks that compress and decompress in parallel. Files smaller than 64 KB fuse into 2 MB blocks. The mapper keeps a decompressed-block cache so archives can be browsed without extracting.

## Usage

```bash
./build/amber
./build/amber ~/data/photos
./build/amber ~/data/photos.hbs
```

Drop a folder or files onto the window. Select the output format at the top
of the compression screen, then choose a preset or adjust the codec settings.
The green indicator marks the active format. Every new job starts with HBS.

| Format | Methods | Layout |
| --- | --- | --- |
| HBS | Mango codec palette | Parallel blocks and small-file fusion |
| ZIP | Deflate, zlib, Store | Independent files, ZIP64 when required |
| 7z | LZMA, LZMA2, Deflate, BZip2, Zstandard, Copy | Non-solid, one stream per nonempty file |

ZIP offers two encoders for standard Deflate (method 8). Choosing zlib keeps
the same ZIP compatibility. For 7z, Zstandard requires a reader supporting the
7-Zip Zstd extension. Choose LZMA or LZMA2 for wider compatibility. Amber lists
only encoders available in the installed Mango build.

### Native levels and presets

Amber reads the inclusive range and suggested levels from Mango's
`Compressor::levels()`. Selecting a codec loads its balanced level. The
range appears under the presets. Fixed codecs have disabled level buttons.

| Preset | HBS | ZIP | 7z |
| --- | --- | --- | --- |
| Fast | Zstd 1 | Deflate 1 | Deflate 1 |
| Balanced | Zstd 2 | Deflate 6 | LZMA 5 |
| Maximum | LZMA2 9 | Deflate 12 | LZMA2 9 |
| Fast extract | LZ4 1 | Deflate 3 | Deflate 3 |
| Store | none | Store | Copy |

Zstd uses native levels 1–22. Choose 0 to store raw files. Old Amber Zstd
level 2 corresponds to native 4. To reproduce the old Zstd setting, double
the old level, with a minimum of 1. Deflate accepts 0–12 and zlib 0–9 in
the standard build. Both use stored DEFLATE blocks at 0. LZ4 uses 1 for
fast encoding and 2–12 for HC. bzip2 uses 1–9, PPMd8 uses orders 2–16,
and none, LZAV and LZFSE have a single setting. Run `mango-compress --help`
for the installed ranges. Rebuild Amber with matching Mango headers and libraries.

HBS compresses once per block. Store bypasses compression trials and
keeps large raw files contiguous. Workers read and checksum smaller raw
blocks in parallel. Once those workers finish, HBS streams contiguous raw
files larger than 4 MiB in bounded chunks, smallest first. This includes
split files that fell back to a single raw block.

ZIP and 7z use one archive writer. Workers encode independent files into
private buffers and report consumed bytes, even while the writer is busy.
The throughput display counts all processed input, including raw copies.
Streaming encoders deliver spans of up to 128 KiB and can report input
progress before producing output. The libdeflate encoder works on a whole
member. Choose zlib in ZIP for incremental progress within a large file.
Only the writer appends data and updates the archive CRC. It can therefore
rewind a speculative 7z stream and replace it with raw bytes. ZIP needs
final sizes for its local headers and buffers compressed members.

In automatic mode ZIP and 7z group files into batches from smallest to
largest. Within a batch workers start larger jobs first to keep the CPU
busy. The writer emits buffered members in increasing size order. A raw
7z copy can run alongside a batch using a fixed-size copy buffer.

Each batch holds up to 512 files and at most 256 MiB of input for 7z LZMA
and LZMA2, or 128 MiB for other codecs. Output buffers and encoder workspaces
are additional memory costs. After the last batch, Amber processes large
files one at a time in increasing size order.

| Encoder | Switch to one file at a time | Threads per large file |
| --- | ---: | --- |
| 7z LZMA2 | 64 MiB | Full pool budget, up to 32 SDK threads |
| 7z LZMA | 256 MiB | Up to two |
| ZIP and other 7z codecs | 128 MiB | One |

LZMA2 divides the available thread budget between file workers for smaller
inputs. During the large-file phase only the SDK schedules encoding work.
The actual number of busy threads depends on the data and encoder settings.
The 7z warnings distinguish limited scheduled parallelism (350 ms) from a
gap in input progress (500 ms).

For 7z LZMA and LZMA2, **One file at a time** dedicates the encoder budget
to a single file and writes each output chunk in order, reusing one input
buffer. This lowers peak memory on multi-file jobs. Parallel files remain
the default for throughput, especially with small files. Writes use normal
OS buffering. Enable verification for a complete readback before publication.

Amber still loads each compression input into memory. Files over 1 GiB stream
directly to storage without compression. The limit applies even when raw fallback is disabled. LZMA and LZMA2
use SDK levels 0–9. Levels 0–4 use fast parsing, 5 is balanced with a
32 MiB dictionary, and higher levels use up to 64 MiB. Mango reduces the
dictionary for smaller inputs. Both writers preserve empty folders and file
modification times. They do not write encryption or platform permissions.
The throughput display and progress bar remain active during file compression.

**Store incompressible raw** skips recompression for known formats. **Raw above**
sets the largest encoded size worth keeping as a percentage of the original.
Fast, Balanced and Fast extract use 95%. Maximum uses 98%. Unchecking the box
tries compression even for known formats. In HBS, failed or expanding blocks still
fall back to raw storage, and files over 2 GiB always stay raw.

All three writers recognize compressed media, web fonts, software packages,
ZIP-based documents and Git object packs by name. Ordinary game `.pack`
files, plain tar archives, BMP and WAV remain eligible for compression.
HBS groups small stored files into shared blocks of up to 2 MiB.

For 7z LZMA and LZMA2 with raw storage enabled and a threshold of 95% or
lower, Amber also samples other files of at least 128 KiB with Zstandard,
when available. It checks the beginning, middle and end. If all samples save less than about 0.5%, Amber can store
the file directly. This can miss compressible regions between samples.
Choose Maximum or disable raw storage to skip this shortcut.

For split files Amber tries to keep the whole file directly mappable when
the combined savings fall short. Pending compressed data is limited to 64 MiB
per archive. Once savings reach the target or the budget fills, HBS keeps
the split layout and writes the buffered compressed parts. Earlier raw parts
retain only their source ranges for the final store pass. Each later part
commits directly from memory, compressed if it meets the threshold and raw
otherwise.

**Verify after compression** is off by default. When enabled, Amber closes the
partial archive and reads it back before publishing it. It compares all bytes
against the CRC32C computed during writing. Cancellation or a mismatch discards
the partial archive. Readback can hit the OS cache and cannot guarantee durable
storage after power loss.

Amber writes HBS 1.1 and reads 1.0 and 1.1. Version 1.1 protects the index,
stored blocks and complete payload with CRC32C. Older tools reject 1.1 archives.
Rebuild Amber against the updated Mango headers and library together.

Drop an `.hbs`, `.zip`, `.7z`, `.rar`, `.iso`, or other Mango container to enter decompress mode. HBS uses the fast block decoder. Other containers extract per file through the container index.

The verification list shows packed size as a percentage of original size
after each file size. Lower percentages mean smaller payloads. Stored files
show 100%. HBS split files include all segments. A tilde marks the shared
block ratio for a fused file. Empty files and entries without an individual
packed size, including solid 7z streams, show a dash.

HBS 1.1 offers two verification modes.

- **Fast verify** checks the index, stored blocks and complete payload with CRC32C. Throughput counts archive bytes. No file contents are decoded. Damaged blocks appear in red on the block map. Every file that references a damaged block is marked **AT RISK**, including files sharing a block.
- **Full verify** also decodes the files and checks their available checksums. Throughput counts reconstructed bytes. Use this mode to test the decoder and file contents.

HBS 1.0 and other containers retain **Verify archive**. Files without a usable checksum are reported as skipped.

After successful compression, choose **Fast verify** or **Full verify** for HBS,
or **Verify archive** for ZIP and 7z, directly on the report. These actions
check the saved archive whether or not automatic readback was enabled.
Choose **Done** to close the report without another check.

Compression, extraction and verification leave a report on screen. Press Enter or Esc to dismiss it. After extraction or verification this returns to the archive contents, where individual results are shown. Existing output names are preserved by choosing a numbered archive or extraction folder.

The live dial shows processed input in MiB/s over roughly the last 320 ms.
Its scale expands automatically. The cyan marker records the peak and the
outer ring tracks overall completion. The report holds the average speed.
Block lanes illustrate recent size ratios, reversing the transformation
during extraction. The strips below show active task slots and the latest
state in each region of the block layout. Containers without block callbacks
use file-level progress.

Formats stored without recompression live in `source/engine/formats.hpp`.

The HBS archive reader and writer are a part of Mango (`mango/filesystem/hbs.hpp`), shared with `mango-compress` and `mango-decompress`. `source/engine/compress.cpp` and `extract.cpp` forward their progress to the UI.

Amber owns the ZIP and 7z container writers in `source/engine/zip.cpp` and
`source/engine/seven.cpp`. Mango supplies the codecs and archive readers.
Run `ninja check-archives` in the build directory for round-trip tests.

## Continuous archive testing

The default build creates `tester` beside `amber`. Both link the same archive engine.
Run these commands from the build directory.

```sh
./tester
./tester --count 40
./tester --seed 42 --case 12 --count 1
./tester /path/to/unchanging/folder
```

With no arguments, the tester cycles through the installed codecs for HBS,
ZIP and 7z until Ctrl+C or the first failure. Each sweep changes levels and
raw fallback settings. Generated inputs include random and repeating data,
empty files and folders, Unicode names and sizes near HBS block boundaries.
A supplied folder is read only. Keep it unchanged and outside the test
workspace. Links and special files are rejected. Allow temporary disk space
for the archive and extracted copy.

Each case checks write readback, HBS fast verification where applicable,
full verification, verified extraction and an independent comparison of
directory names, file names, sizes and every byte. The terminal progress
bar becomes one result line with compression throughput. Redirected output
contains completed lines without progress updates.

Successful cases and Ctrl+C clean up their own temporary directories. The
first failure exits with status 1 and prints the workspace path, diagnosis
and replay command. Keep `failure.txt` and the remaining files in that
directory for investigation. Replay with the same build and codec set.
Failure reports can contain local paths and filenames.

## Sound

Sound starts on at 35% volume. Click **FX** below the drop instructions or in the header
or press **M** to mute or re-enable it. Drag the slider or scroll over it
to adjust volume. Idle startup is silent.

Folder and archive indexing use a paper rustle. LZMA, LZMA2, bzip2 and
PPMd8 use the heavy truck engine during compression. Other compressors
and extraction use the supercharged V8.

The engine and turbine follow measured throughput, independent of dial range.
Scanning, verification, completion, cancellation and errors have distinct cues.
Amber mixes recorded loops and a turbo release at 48 kHz through Mango’s stereo mixer.
It loads the clips when you first enable FX and falls back to synthesis if
the recordings are unavailable. The playback
layer uses AudioToolbox on macOS, WinMM on Windows and ALSA on Linux.
On Linux, install the ALSA development package before configuring Mango for sound.
Without it, Amber still builds and runs silently.

## Themes

Amber starts with V8. Click **THEME** on the drop screen to cycle through
installed folders in name order. With one installed theme, the same button
reloads it. The choice lasts for the session. Use `./build/amber --theme v8`
to select a folder at launch. A failed switch leaves the current theme active.

| Launch option | Display |
| --- | --- |
| `--theme v8` | Amber resin, racing instruments and engine audio |
| `--theme afterglow` | Neon skyline and a highway that reverses on extraction |
| `--theme reactor` | Plasma filaments and ion trails colored by recent block ratios |
| `--theme galaxy` | Spiral starfield, neon throughput trace and luminous throughput readout |

The three animated themes are silent. They use 24 fps on the drop screen.
All throughput graphs show 9.6 seconds with 20 ms sample spacing. Galaxy adds a numeric readout. On dial themes the outer ring tracks completion and the small marker
holds peak throughput. The report settles on average throughput.

To create a theme, copy `data/themes/v8/` to a new folder under `data/themes/`,
change `name` in `theme.cfg` and edit the copy. No rebuild is needed.
Use trusted themes only. Amber compiles their shaders locally.

- Keep `version 1` and the palette entries. Colors are linear RGBA.
  RGB can exceed 1 for HDR highlights. Alpha ranges from 0 to 1.
- Paths are relative to the theme folder and use forward slashes without
  spaces. Use 3:2 artwork for `art`, or omit it to render the drop screen
  in the shader with `mode == -2`. The Afterglow and Reactor themes share the meter
  through `#include <amber/meter.glsl>` and supply `scene` and `dialDetail`. Add a `font` line for a custom font
  or omit it to use the shared IBM Plex Sans.
- Galaxy uses the optional `texture` and `detail` paths as a pair of mipmapped
  textures at set 0, binding 0. Its local reference assets are ESO
  `eso9845d.jpg` and Pngtree “Cosmic wonders” (15947075). Confirm permission
  and credit requirements for both files before redistribution.
- `traceCore`, `traceInner` and `traceOuter` independently color the line,
  tight glow and wide halo in linear RGBA. Alpha scales each layer’s intensity.
- The optional `gauge pulse` setting uses the theme font for the readout
  and left-hand scale. Galaxy draws the grid in the instrument shader.
  All themes share a compute pass that draws and blurs a 9.6-second trace from 481 values
  spaced 20 ms apart. Missed intervals use interpolated rates.
  The push constants retain 32 summary samples and 32 block ratios.
- Keep the fragment shader push constants in sync with `Instruments` in
  `source/renderer.hpp`. The host supplies the dashboard geometry, labels,
  timing, job state and throughput history.
- Use `profile silent` for no audio or `profile v8` for the engine mixer.
  The seven recordings form one bank. The mixer uses synthesized effects
  if the bank is incomplete. `speedScale` controls the engine response
  independently of the displayed throughput.

### Optional music

Place one track in `data/themes/v8/music/` as `elevator.ogg` (Vorbis), `elevator.mp3`
or `elevator.wav`. Amber checks in that order.

When a job's ETA stays above 40 seconds for three seconds, Amber fades in
the track and lowers the effects. The track loops until the ETA reaches
10 seconds, then fades out. Ending the job stops playback. The FX mute
and volume controls apply to both music and effects.

Build Mango with `MANGO_BUILD_AUDIO=ON`. Mango streams stereo music on a
background thread. Amber centers the engine loops and varies their pitch
with throughput.

### Recording credits

The CC0 vehicle recordings in `data/themes/v8/audio/` were trimmed, filtered and level matched.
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

Use a C++20 compiler, CMake 3.21 or newer, Git and Ninja. The standalone
presets download verified snapshots of Mango and Iris into the build directory
and compile them with the app. No separate checkout or installation of either
library is needed. The first configure requires internet access.

### macOS

Install Xcode Command Line Tools and Homebrew. Install the [Vulkan SDK for macOS](https://vulkan.lunarg.com/sdk/home#mac)
with the Vulkan loader and MoltenVK available to the system. Then run

```sh
brew install cmake ninja pkg-config glslang fmt zlib libdeflate zstd little-cms2 \
  jpeg-xl openjpeg webp libavif libheif libraw lz4 bzip2 freetype harfbuzz
```

### Linux (Debian or Ubuntu)

Install a Vulkan driver for your GPU. These packages enable the X11 backend
and common codecs. Mango detects additional optional codecs and window
backends at configure time.

```sh
sudo apt-get update
sudo apt-get install git cmake ninja-build pkg-config g++ libfmt-dev zlib1g-dev \
  libdeflate-dev libzstd-dev liblcms2-dev liblz4-dev libbz2-dev libvulkan-dev \
  glslang-dev glslang-tools libfreetype-dev libharfbuzz-dev libx11-dev \
  libxext-dev libxrandr-dev libjxl-dev libopenjp2-7-dev libwebp-dev \
  libavif-dev libheif-dev libraw-dev libasound2-dev
```

### Compile and run on macOS or Linux

```sh
git clone https://github.com/t0rakka/amber.git
cd amber
cmake --preset standalone
cmake --build --preset standalone
./build-standalone/amber
```

### Windows

Use a Visual Studio 2022 Developer PowerShell with Desktop development with
C++, Git, CMake and Ninja on PATH. Install a Vulkan-capable graphics driver.
If you already have a current bootstrapped vcpkg, set `VCPKG_ROOT` to its
directory and skip the first three commands.

```powershell
git clone https://github.com/microsoft/vcpkg.git
$env:VCPKG_ROOT = (Resolve-Path .\vcpkg).Path
& "$env:VCPKG_ROOT\bootstrap-vcpkg.bat" -disableMetrics

git clone https://github.com/t0rakka/amber.git
cd amber
cmake --preset standalone-vcpkg
cmake --build --preset standalone-vcpkg
.\build-standalone-vcpkg\amber.exe
```

CMake points vcpkg at the pinned Mango `vcpkg.json` before loading the
toolchain. It installs the `base`, `image` and `vulkan` features under
`build-standalone-vcpkg/vcpkg_installed`. The first build can take a while.
If vcpkg reports a missing baseline or port version, update your full vcpkg
checkout with `git pull --ff-only` in its directory and rerun its bootstrap script.

### Development with installed libraries

If Mango (with Vulkan and window support, plus audio) and Iris are already installed,
use `cmake --preset default` followed by `cmake --build --preset default`.
For installed packages with the vcpkg toolchain use `vcpkg` in both commands.
These presets share `build/`. Use a clean build directory when switching toolchains.

### Updating the pins

Each app owns its [dependency pins](cmake/standalone.cmake). To update a
library, change its full Git commit and the SHA-256 of the corresponding
`https://codeload.github.com/t0rakka/<library>/tar.gz/<commit>` archive
together. Reconfigure and rebuild. The installed-package presets ignore the pins.

Assets load from `../data/` relative to the binary, or from `amber.hbs` beside the executable.

## Packaging

Run these optional targets from the build directory. Standalone builds compile
`mango-compress` on demand. Installed builds need it on PATH. Normal builds use loose assets and skip packaging.

- `ninja pack` rebuilds `amber.hbs` beside the executable on any platform.
  It contains the contents of `data/`, including all themes and shared assets.
  This archive takes priority at launch. Repack after edits or move it away
  to resume live development with loose files.
- On Windows, `ninja zip` creates an unsigned `amber.zip` with `amber.exe`,
  the DLLs beside it, a freshly packed `amber.hbs` and the license.
  It replaces the staging directory `zip/` under the build directory and leaves any development
  archive beside the executable untouched. Use a clean Release build with
  the required runtime DLLs present.
