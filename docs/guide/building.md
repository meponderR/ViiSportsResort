# Manual building

These steps are for Windows x64. For Linux, read them first and then [what differs](#linux).

::: tip Only want to play?
Use the [desktop builder](/guide/builder). It runs all of these steps for you and downloads the tools, without a clone. This
page is for working on the code, or for running each step yourself.
:::

::: danger Written entirely by AI
The build scripts and these steps were written by AI. Read scripts before you run them.
:::

## What you need

**Your own game.** A dump of *Wii Sports Resort*, PAL `RZTP01`, Rev 0. Its `main.dol` must have SHA-256
`855e4ffe4f8d69d172c44b05ec3a4ddb89645bebfadca41c98effab69111d448`. Other regions will not work.

**Wii system fonts.** `font_western.bin` and `font_japanese.bin`, supplied by you.

**Tools**, with the versions used in development:

| Tool                                                                | Version             | Put it in                         |
| ------------------------------------------------------------------- | ------------------- | --------------------------------- |
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (ucrt, x86_64) | 20260616 (Clang 22) | `tools/portable-tools/llvm-mingw` |
| CMake                                                               | 4.3.3               | `tools/portable-tools/CMake`      |
| Ninja                                                               | 1.13.2              | `tools/portable-tools/Ninja`      |
| [decomp-toolkit](https://github.com/encounter/decomp-toolkit)       | 1.8.4               | `tools/bin/dtk.exe`               |
| .NET SDK                                                            | 8                   | installed                         |
| Python                                                              | 3                   | installed                         |

You also need a Vulkan GPU, a lot of RAM for the translated code (development used 64 GB; lower the job count
below if you have less), and a headset with an OpenXR runtime such as SteamVR or Meta Quest Link.

All commands run from the repository root in PowerShell.

## 1. Extract your disc

Put the image at `disc\wii_sports_resort.rvz`.

```powershell
tools\bin\dtk.exe disc extract disc\wii_sports_resort.rvz build\extracted
```

## 2. Build Dawn (Vulkan only)

Downloads a pinned Dawn source archive, patches it and builds it into `tools\dawn-vulkan`.

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_dawn_vulkan.ps1
```

## 3. Build the translator and translate the game

```powershell
dotnet build src\translator\src\Translator.Cli -c Release
```

```powershell
src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe translate-recursive 0x80006310 --project projects/wsr/recomp.yml --threads 8 --output-metadata build/generated/base_translation_output.json
```

```powershell
src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe generate-data-init --project projects/wsr/recomp.yml
```

```powershell
src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe emit-build-shards --project projects/wsr/recomp.yml --base-metadata build/generated/base_translation_output.json --base-functions-dir build/generated/functions --native-source-dir src/runtime/src --out build/generated/build_shards
```

## 4. Configure CMake (once)

```powershell
$env:PATH = "$PWD\tools\portable-tools\llvm-mingw\bin;$PWD\tools\portable-tools\Ninja;$env:PATH"
tools\portable-tools\CMake\bin\cmake.exe -S src/runtime -B build/win-vulkan -G Ninja `
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
  -DMKW_GENERATED_DIR="$PWD/build/generated" `
  -DMKW_TRANSLATED_SHARD_MANIFEST="$PWD/build/generated/build_shards/shards.cmake" `
  -DFETCHCONTENT_SOURCE_DIR_DAWN_PREBUILT="$PWD/tools/dawn-vulkan" `
  -DMKW_BUILD_TESTS=OFF -DMKW_TRANSLATED_COMPILE_JOBS=8
```

## 5. Build and stage

Regenerates the shards, compiles, and copies the game and its files to `build\out`. `-SmokeTest` launches it
for ten seconds and prints the end of the log. The extracted disc goes to `build\out\disc` as hard links, which take
no extra space (copies on a drive that cannot link).

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -SmokeTest
```

The CMake target keeps its upstream name, `WiiCompiled`, and produces `ViiSportsResort.exe`.

## 6. Run

Copy the two font files into `build\out`, then start `build\out\ViiSportsResort.exe`. The first run writes
`build\out\UserData\Config.toml`. It needs a VR headset: without one it shows a message and closes. (`-SmokeTest`
passes `--smoke-test`, which lets that check run without one.)

`build\out` is self-contained and can be moved anywhere. The game uses the `disc` folder next to it unless
`[paths] dvd_root` names an existing folder; a relative path there starts from `UserData`.

See [Playing](/guide/playing) for controls and more settings.

## Linux

The same steps make a native Linux game. Differences:

- **Tools:** the Linux builds of LLVM-MinGW, CMake, Ninja and decomp-toolkit go in the same folders. That LLVM-MinGW also
  compiles native Linux programs, with the system's C++ library. Install `g++` and the X11, Wayland, audio and
  Vulkan development packages; the [desktop builder](/guide/builder#linux) lists them for your system.
- **Dawn (step 2):** `bash tools/build_dawn_linux.sh` makes `tools/dawn-linux-x86_64`.
- **Translator (step 3):** the program is `Translator.Cli`, without `.exe`.
- **Configure (step 4):**

```bash
export PATH="$PWD/tools/portable-tools/llvm-mingw/bin:$PWD/tools/portable-tools/Ninja:$PWD/tools/portable-tools/CMake/bin:$PATH"
cmake -S src/runtime -B build/linux-vulkan -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
  -DMKW_GENERATED_DIR="$PWD/build/generated" \
  -DMKW_TRANSLATED_SHARD_MANIFEST="$PWD/build/generated/build_shards/shards.cmake" \
  -DFETCHCONTENT_SOURCE_DIR_DAWN_PREBUILT="$PWD/tools/dawn-linux-x86_64" \
  -DMKW_BUILD_TESTS=OFF -DMKW_TRANSLATED_COMPILE_JOBS=4
```

- **Build and stage (step 5):** `bash tools/build.sh --smoke-test`. The game is `build/out/ViiSportsResort`.

**64-bit ARM.** The game compiles for arm64 too, but it has only been started under emulation. To cross-compile it, set
`MKW_LINUX_SYSROOT` to an arm64 root folder (for example from `debootstrap`) that has `g++` and the same development packages. Then
run `tools/build_dawn_linux.sh --arch aarch64`, and configure into another folder with
`-DCMAKE_TOOLCHAIN_FILE="$PWD/src/runtime/cmake/linux-aarch64.cmake"`, `tools/dawn-linux-aarch64` as Dawn and your system's `clang` and `lld`.
`-DMKW_ARM_CPU=` sets the processor to compile for.

To try VR without a headset, use [Monado](https://monado.freedesktop.org)'s simulated one: start `monado-service` with
`SIMULATED_ENABLE=1` and the game with `XR_RUNTIME_JSON` set to Monado's `openxr_monado.json`.

## Optional: American English text

PAL English and metric units can be swapped for the American wording and units, built from your own NTSC-U
disc (`RZTE01`). The original files are not changed.

```powershell
python tools/make_us_text.py disc/wii_sports_resort_usa.rvz build/extracted
```

The [desktop builder](/guide/builder#american-english-text) does the same without Python. Run step 5 again afterwards to put the text in the game's folder.

## Re-translating

Only needed when `projects/wsr/recomp.yml` changes: repeat the `translate-recursive` command from step 3, then
step 5.

## Running the docs

These pages are a [VitePress](https://vitepress.dev) site in `docs/`. It needs Node.js.

```powershell
npm install --prefix docs
```

```powershell
npm run dev --prefix docs
```

## Releasing the desktop builder

Makes the archive for the system it runs on, on Windows `build\release\ViiSportsBuilder-<version>-win-x64.zip`. The
version is the one in `src/builder/Cargo.toml`. It takes only files git would track, plus your `tools\dawn-vulkan` and the
[Quest kit](/technical/quest#the-quest-kit-in-the-released-builder),
and stops if it finds game data or a path of your PC in the result. It uploads nothing. It needs
[Rust](https://rustup.rs) 1.91 or newer, the .NET SDK, Python and git.

```powershell
python tools/quest_kit.py
```

```powershell
python tools/package_builder.py
```

On Linux it takes your `tools/dawn-linux-<arch>` instead, and needs the
[packages Tauri lists](https://v2.tauri.app/start/prerequisites/#linux). On macOS there is no Windows build of Dawn, so take it from the
Windows release: `python3 tools/package_builder.py --dawn-from ViiSportsBuilder-<version>-win-x64.zip`.

### With GitHub Actions

No workflow needs a disc, fonts or any secret.

- **Builder tests** (`.github/workflows/builder.yml`) tests the builder on Windows and Linux (x64 and arm64) on every push to `main` and every pull request that
  changes it.
- **Builder package** (`.github/workflows/release.yml`) makes the Windows zip and, for Linux, a `.tar.gz` for x64 and one for arm64. The Linux jobs start after
  the Windows one, because they take the Quest part from its zip. They also compile the game's own code with an empty stand-in for the game.
  - For a push to `main` that changes the sources, or started by hand (**Run workflow**), it is a **dev build**, such as
    `ViiSportsBuilder-0.1.1-dev.1a2b3c4-win-x64.zip`. Find it at the bottom of the run's page under **Artifacts**. It is kept
    for 30 days, and GitHub only lets you download it when you are signed in.
  - For a tag it goes into a **draft** release, which you check and publish yourself. The tag must be `v` and the version, such
    as `v0.1.1`, and [`docs/about/changelog.md`](/about/changelog) must have a section for that version: it becomes the release's text.
    Do not mark it as a pre-release, not even a beta: the builder would not offer it as an update.
- **Docs** (`.github/workflows/docs.yml`) publishes these pages to GitHub Pages when they change on `main`.

Let a dev build finish on `main` before the first tag, and again after a change to how Dawn is built. Dawn takes most of the
time; it is then kept in the cache, which a tag can only read from the default branch.
