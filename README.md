<p align="center"><img src="docs/public/branding/banner.svg" alt="ViiSports Resort" width="720"></p>

# ViiSports Resort · public beta 0.1.1

> [!WARNING]
> **This project is entirely written by AI**, directed and headset-tested by one person, **meponder**. No human has reviewed
> the code. Expect bugs and rough edges.

An unofficial VR port of **Wii Sports Resort** for PC VR and Quest. You play in first person, and your controllers are the
sword, club, paddle or ball. It is a native Vulkan and OpenXR program made by static recompilation, not an emulator.

**You need your own copy of the game** (PAL `RZTP01`, Rev 0). No game files are included.

**[Documentation](https://meponderr.github.io/ViiSportsResort/)** · **[Controls](https://meponderr.github.io/ViiSportsResort/guide/playing)** · **[Status of every sport](https://meponderr.github.io/ViiSportsResort/sports/)**

## Quick start

The **desktop builder** makes the game from your disc image and starts it. These steps are for Windows. For Linux, which nobody has
played in a real headset yet, see [Linux](https://meponderr.github.io/ViiSportsResort/guide/builder#linux).

1. Download `ViiSportsBuilder-<version>-win-x64.zip` from the [latest release](https://github.com/meponderR/ViiSportsResort/releases/latest).
2. Unpack it anywhere you can write to and start `ViiSportsBuilder.exe`.
3. On **Build**, choose your disc image, add your Wii's two font files and press **Build**. To play without a PC, choose
   **Quest** at the top first.
4. On **Miis**, make your own Mii.
5. Start your headset's OpenXR runtime and press **Play**.

The [full quick start](https://meponderr.github.io/ViiSportsResort/guide/builder#quick-start) lists everything you need. To work on the code, see
[Manual building](https://meponderr.github.io/ViiSportsResort/guide/building).

## What works

All twelve sports can be played in first person: Swordplay, Golf, Table Tennis, Archery, Bowling, Frisbee, Basketball, Wakeboarding,
Power Cruising, Canoeing, Cycling and Air Sports. Some are polished, some are new, and Skydiving, Pickup Game and Island Flyover can
cause strong nausea. On Quest, several sports run below 60 fps.

See the [state of each sport](https://meponderr.github.io/ViiSportsResort/sports/) and the [release notes](https://meponderr.github.io/ViiSportsResort/about/changelog). Found a problem?
[Report it](https://github.com/meponderR/ViiSportsResort/issues/new/choose).

## Credits

Built on [WiiCompiled](https://github.com/patchzyy/wiicompiled), [WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR),
[ResortCompiled](https://github.com/redluigi323/ResortCompiled), [heurazy's VR ports](https://github.com/heurazy/Wiicompiled_VR-PLUS)
and [aurora](https://github.com/encounter/aurora). See the [credits](https://meponderr.github.io/ViiSportsResort/about/credits) and
[third-party notices](THIRD-PARTY-NOTICES.md) for everyone whose work is used.

## License

[GPL-3.0](LICENSE). Third-party parts keep their own licenses. Not affiliated with or endorsed by Nintendo.
