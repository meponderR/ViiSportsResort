# The desktop builder

::: danger Written entirely by AI
The builder was written by AI. Back up anything you care about before letting it touch it.
:::

**This is the way to get the game.** You bring your disc image and fonts; the builder does the rest. If you want to work on
the code or run each step yourself, see [Manual building](/guide/building).

It is an app with four pages: **Play** starts the game, **Build** makes it from your own disc, **Miis** edits the Miis
on the game's virtual NAND, and **Saves** backs up your progress and moves it to and from a Quest. It is written in Rust with [Tauri](https://tauri.app).

| System       | How to get it                      |
| ------------ | ---------------------------------- |
| Windows x64  | [The release](#getting-it)         |
| Linux x64, arm64 | [The release](#linux)          |
| macOS        | [From a clone](#from-a-clone)      |

**On Linux** the builder makes a native Linux game, without Wine: see [Linux](#linux).

**On macOS** it makes the Windows game and starts it with Wine (`wine` on the `PATH`, or the program named in the
`VIISPORTS_WINE` variable). The game needs an OpenXR headset, which Wine probably cannot give it. This is untested.

## Quick start

You need, on Windows:

- your own disc image of *Wii Sports Resort*, PAL `RZTP01`, Rev 0 (`.rvz`, `.iso` or `.wbfs`)
- your Wii's system fonts, `font_western.bin` and `font_japanese.bin`
- a Vulkan graphics card, a VR headset with an OpenXR runtime (or a Quest), about 10 GB of free space and an internet connection
- the [Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe)

Then:

1. [Get the builder](#getting-it), unpack it anywhere you can write to (not `Program Files`) and start
   `ViiSportsBuilder.exe`.
2. On the **Build** page, choose your disc image, add the two fonts and press **Build**. For a Quest without a PC, choose
   [**Quest**](#for-quest) at the top first.
3. On the **Miis** page, make your own Mii.
4. Start your headset's OpenXR runtime and press **Play**. The controls are in [Playing](/guide/playing).

## Getting it

Download `ViiSportsBuilder-<version>-win-x64.zip` from the [latest release](https://github.com/meponderR/ViiSportsResort/releases/latest). The program is not signed, so
Windows may say that it protected your PC. The release page has the zip's SHA-256 if you want to check it; then choose **More info**
and **Run anyway**.

The release needs no clone, .NET, Python or Visual Studio.

| In the folder          | What it is                                                                                         |
| ---------------------- | -------------------------------------------------------------------------------------------------- |
| `ViiSportsBuilder.exe` | The builder and launcher                                                                           |
| `THIRD-PARTY.txt`      | Licences of the libraries in it                                                                    |
| `kit\`                 | The sources, with the translator and Dawn already built, plus the downloaded tools and build files |
| `ViiSportsResort\`     | The finished game, after a build                                                                   |
| `ViiSportsQuest.apk`   | The finished Quest app, after a build for Quest                                                    |
| `mii-backups\`         | Backups of the Mii database                                                                        |
| `save-backups\`        | Backups of your saves, with their Miis                                                             |

`kit\build` and `kit\tools\portable-tools` can be deleted after a build; a later build makes them again.
The release can also build the [Quest version](#for-quest).

### Updating

When it starts, the builder asks GitHub whether there is a newer release. If so, a notice appears under the page names. **Update**
downloads the release, checks its SHA-256, replaces the builder and starts it again. It never does that without asking.

- Your game, saves, Miis, backups and the disc's files stay. If something goes wrong, the old version is put back.
- The game itself is not updated by this. After an update the builder opens the **Build** page, where a note says that your game (or Quest
  app) is still from the older version, until you press **Build**. The Play page says so too.
- Only the steps that are needed are ticked. Compiling always is, but it skips what did not change. A build tool is downloaded again only if
  the new version needs another version of it, and the game is translated again only if the translator changed. Another compiler means that
  everything is compiled again, which takes as long as the first time. The disc is not needed again.
- Anything you changed yourself in the sources in `kit\` is replaced.
- In a clone, and on Linux and macOS, the notice only opens the release's page.
- A dev build only notices releases with a higher version number than its own. Pre-releases are left out.

Nothing about you is sent: GitHub sees your IP address and the builder's version, as with any download.

### From a clone

This needs [Rust](https://rustup.rs) 1.91 or newer, the .NET SDK (8 or newer) and Python. The game then
goes to `build\out`. Run this in `src/builder`:

```powershell
cargo run --release
```

`cargo run --release --example build -- <kit or clone> [disc] [--us-disc=<disc>] [--smoke-test]` runs the same steps without a window.

### Linux

::: warning Not played in a headset yet
The Linux game has only been run with a simulated headset. Nobody has played it with a real one. The arm64 version is even
less tested: its game has only been started under emulation, and its builder not at all.
:::

The builder and the game run natively, without Wine. You need Ubuntu 24.04 or a system as new (glibc 2.39), with WebKitGTK 4.1 and
OpenSSL 3. On Ubuntu:

```bash
sudo apt install libwebkit2gtk-4.1-0
```

1. Download `ViiSportsBuilder-<version>-linux-x64.tar.gz`, or `linux-arm64` for a 64-bit ARM computer, from the
   [latest release](https://github.com/meponderR/ViiSportsResort/releases/latest).
2. Unpack it with `tar -xzf` and start `ViiSportsBuilder` in it.
3. Go on with step 2 of the [quick start](#quick-start). Start your headset's OpenXR runtime, such as SteamVR or Monado, before you
   press **Play**.

What differs from Windows:

- The game needs a C++ compiler's libraries and some development packages. **What you need** on the Build page names the
  missing ones with the command that installs them (`apt`, `dnf` or `pacman`).
- From a clone, Tauri needs the [packages it lists](https://v2.tauri.app/start/prerequisites/#linux), and the first build also compiles
  Dawn, the graphics library. That takes a few minutes and about 1 GB of space. The release has it already.
- Google makes no `adb` for arm64. For a Quest, install your system's (`sudo apt install adb`).
- The game is `ViiSportsResort`, without `.exe`, in the same kind of folder as on Windows.

## Play

**Play** starts the game, or the page says what is still missing. The game only runs in VR: start your headset's
OpenXR runtime first, or it closes with a message.

You need a Mii of your own first. The six that come with the game (Player 1 to 4, Mii 5 and Mii 6) do not count until you
change one. **Make your Mii** opens the Miis page. Only this Play button checks it: `ViiSportsResort.exe` and the Quest app
start without one.

**Game settings** are available after the first start and while the game is closed: frame interpolation, the headset's
refresh rate and resolution, what the desktop window shows, [Recording mode](/guide/recording#recording-mode), volume, mute,
the frame rate display and American text. They are kept in the game's [`Config.toml`](/guide/playing).

The game folder is self-contained: the disc is in `disc\` and your saves and settings in `UserData\`. Move or rename it
as you like and start its `ViiSportsResort.exe` directly. Do not share it: it contains Nintendo's game.

**Change folder** tells the builder where the game is, for playing, building and Miis:

- a folder with `ViiSportsResort.exe`: that game is used, for example after you moved it
- an empty folder: the next build goes there
- a folder with other things in it: the game gets a `ViiSportsResort` folder inside

Nothing is moved or deleted, so saves, settings, Miis and fonts stay in the old folder. The choice is kept in
`game-folder.txt` next to the builder (`build\game-folder.txt` in a clone).

## Build

Choose your disc image, then press **Build**. The page lists what is missing and runs the steps of
[Manual building](/guide/building) for you. Steps already done are left unticked; tick one to run it again. At the top you can switch
from **Desktop** to **Quest**. The log is also written to `build/logs/builder.log`.

The first step downloads the compiler and other tools that are missing (about 250 MB, from their GitHub releases) and
checks their SHA-256. **Add** next to the fonts copies your two font files next to the game. The number of compile jobs is
chosen from your PC's memory; lower it under **Options** if the compiler runs out.

### American English text

If you want the American wording and units instead of the PAL English ones, choose your own American disc image (`RZTE01`) next
to **American text**. You still need the PAL disc: only the text comes from the American one. The step **Add the American text**
appears and takes a second. In a game that is already built, leave the ticked steps as they are and press **Build** again.

Turn it off or on with **American English text** in the game settings. The text is Nintendo's, so it is not included and you must not share it.

### For Quest

The release makes the Quest app from your disc and fonts without Android Studio. Everything except the game is already
compiled in it; your computer compiles the game, puts it in the app and signs that. The first time, it also downloads about
10 MB of Google's Android NDK and, if you have no `adb`, Google's platform tools (8 to 17 MB). Both are under the
[Android SDK licence](https://developer.android.com/studio/terms).

To put it on the headset, turn on [developer mode](https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/),
connect it over USB and allow USB debugging in it. **What you need** shows whether it is found. Close ViiSports on the headset
first. The steps for the headset are switches under **Options**:

- **Install on the headset** installs the app or updates it. Your saves stay.
- **Copy the game data** sends the disc's files (about 850 MB) if they are not there yet, or only the American text if just that is new, and the save and Miis of this computer
  if the headset has none. A later version with other settings replaces `Config.toml` on the headset and keeps yours as
  `Config.old.toml`.
- **Launch it** starts the game. Otherwise it is in the headset's library under *Unknown sources*.

`ViiSportsQuest.apk` contains the game: do not share it. It is signed with the `debug.keystore` in the `.android` folder of your
user folder, or the one Android Studio already uses. Keep that file. Without it a newer version cannot replace the app, and
uninstalling the app deletes its saves, so back them up on the **Saves** page first.

From a clone the Quest build still needs Android Studio: see [Quest standalone](/technical/quest).

## Miis

The list is the game's Mii database (`RFL_DB.dat`, up to 100 Miis), from this computer or from a Quest over USB. You can
add, edit, delete, import and export (`.rsd`) Miis. Close the game before changing anything. Each change copies the
previous database to a `mii-backups` folder first. This page only copies the Mii database to or from the headset, never
your game saves.

**New Mii** works without the editor too: you give it a name, a favourite colour and a gender, and it gets an ordinary face.

A new Mii starts without scores. To keep the progress of a Mii you already played as, edit that one instead.

### Setting up the editor

Choosing faces and editing use [mii-creator](https://github.com/AnonymousUser98/mii-creator) inside the app. Listing,
deleting, importing and exporting work without it.

1. **Choose file**: your `FFLResHigh.dat`, the Mii head resource. It is Nintendo's data, so you supply your own copy.
2. **Set up**: downloads mii-creator from GitHub at a fixed commit, plus the 12 packages it needs and the esbuild
   bundler from npm, and builds it into `build/mii-editor` (in the release, `kit/build/mii-editor`). It needs an internet
   connection once, but not Node.js. The npm files have fixed versions and their SHA-512 is checked.

mii-creator has no licence file, so none of its code is in this repository. The editor runs in a
frame that is blocked from the network and from the builder's commands.

### What a Wii Mii cannot hold

The editor was made for newer consoles. Hats, clothes colours, face paint, stretched features, extra hair and eye
styles and extra colours do not exist on the Wii. If you pick one, the app says so before saving and replaces it.
Deleting a Mii that a save file uses means that save no longer finds it.

## Saves

A save is your progress (`Sports2.dat`) **and** your Miis (`RFL_DB.dat`). They always go together, because the save finds
its players by their Miis. Settings are not part of it.

- **Back up** puts the save of this computer or of the Quest in a dated `.zip` in `save-backups` (`build\save-backups` in
  a clone).
- **Restore here** and **Restore to Quest** put a backup back.
- **Copy to Quest** and **Copy to this computer** replace the save and all Miis on the other side. Nothing is merged. You are
  told if the save you are about to replace is the newer one.

Before anything is replaced, it is backed up. Damaged saves and backups are refused. Close the game on both sides first; on
the headset, really close it instead of only going home.

The Quest needs a USB cable (or adb over Wi-Fi), USB debugging allowed for this computer, and Android's `adb`. The game data must
already be on it. Quest versions from before this page keep their save unreadable for the computer: install the current
one and start it once.
