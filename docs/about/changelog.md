# Release notes

The section of a version is also the text of its [release on GitHub](https://github.com/meponderR/ViiSportsResort/releases).

## 0.1.1

The first version for Linux. The game itself plays the same as in 0.1.0.

- **Linux**: the desktop builder now comes for 64-bit PCs (`linux-x64`) and 64-bit ARM (`linux-arm64`). It makes and starts a native Linux
  game, without Wine.
- A build from a fresh clone no longer stops at the translator.

### Known problems

- **Nobody has played the Linux game in a real headset yet.** The x64 game was run with a simulated one. The ARM game has only been started
  under emulation, and the ARM builder has not been used at all. Please [report](https://github.com/meponderR/ViiSportsResort/issues/new/choose) how it goes.
- On Linux the builder tells you about a new version but does not install it: download it yourself.
- Google makes no `adb` for ARM Linux. To put the Quest app on a headset from there, install your system's `adb`.
- The known problems of 0.1.0 below are still there.

### What you need on Linux

- your own disc image of the PAL version (`RZTP01`, Rev 0) and your Wii's two font files. No game files are included
- Ubuntu 24.04 or something as new (glibc 2.39), WebKitGTK 4.1, a Vulkan graphics card, a VR headset with an OpenXR runtime such as SteamVR
  or Monado, and about 10 GB of free space

See [Linux](https://meponderr.github.io/ViiSportsResort/guide/builder#linux) for how to start. For Windows nothing changed: see 0.1.0 below.

## 0.1.0

The first public beta: *Wii Sports Resort* in VR, for PC VR and Quest, made from your own disc.

### What is in it

- **Twelve sports in first person**, with your hands as the sword, club, paddle, disc, ball, bow or handlebar: Swordplay, Golf, Table
  Tennis, Archery, Bowling, Frisbee, Basketball, Wakeboarding, Power Cruising, Canoeing, Cycling and Air Sports.
  [The state of each](https://meponderr.github.io/ViiSportsResort/sports/) is in the docs.
- **The desktop builder** for Windows: it makes the game from your disc image, starts it and changes its settings.
- **Quest standalone**: the builder also makes the Quest app and puts it on your headset, without Android Studio.
- **Miis and saves**: edit your Miis, back up your progress and copy it between PC and Quest.
- **Recording mode** for videos: a 16:9 desktop window with one eye's view, and less work for the graphics card.
- **American English text** and units, if you also own the American disc.
- **Updates**: the builder tells you about a new version, installs it if you want, and then redoes only the build steps that are needed.

### Known problems

- **Skydiving**, **Pickup Game** and **Island Flyover** can cause strong nausea.
- On Quest, several sports run below 60 fps, Basketball can freeze for seconds and Golf has shading problems.
- On-screen tips still describe the Wii Remote in the newer sports.
- Showdown's frame pacing is uneven, and a shadow can flicker on the ground in Table Tennis.
- There is one player only, so Dogfight, which needs two, cannot be played.

### What you need

- your own disc image of the PAL version (`RZTP01`, Rev 0) and your Wii's two font files. No game files are included
- 64-bit Windows 10 or 11, a Vulkan graphics card, a VR headset with an OpenXR runtime or a Quest, and about 10 GB of free space

Start with the [quick start](https://meponderr.github.io/ViiSportsResort/guide/builder#quick-start), and [report problems](https://github.com/meponderR/ViiSportsResort/issues/new/choose) you find.
