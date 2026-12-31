# Goal of the project

::: danger Written entirely by AI
Written by AI coding agents under the direction of **meponder**, who does the headset testing. No human has
reviewed the code.
:::

**Play *Wii Sports Resort* in VR as if you were there**: the island around you, and the sword, club, paddle,
disc or ball in your own hand.

That means three things:

1. **A native port, not an emulator.** The PowerPC code on your disc is translated to C++ ahead of time and
   compiled for your PC, so the game can be hooked and changed function by function.
2. **Real stereo VR.** Both eyes are rendered from the game's own draw calls, with head tracking, at your own
   height.
3. **Motion controls that replace the Wii Remote.** Each sport reads your tracked hands. Where possible the game
   keeps doing the scoring and physics; where a Wii Remote gesture cannot be faked, ViiSports computes the hit
   or throw itself and writes it into the game.

## Principles

- **Bring your own disc.** Nothing of Nintendo's is distributed.
- **No guessed addresses.** Every hook is checked against the binary or the translated code.
- **Vulkan only.** No Direct3D, so the same renderer can reach Windows, Quest and Linux.
- **Vanilla where it counts.** When a change makes a sport easier or less faithful, it is listed as an
  *opinionated change* on that sport's page, with the reason.

## Platforms

| Platform                  | State                                                |
| ------------------------- | ---------------------------------------------------- |
| Windows x64 PCVR (OpenXR) | The main version                                     |
| Windows flat screen       | Only for development: the game needs a headset       |
| Meta Quest 3 standalone   | Runs, but [below 60 fps](/technical/quest) in several sports |
| Linux x86_64 PCVR (OpenXR) | Builds and runs with a simulated headset; [not played in a real one yet](/guide/builder#linux) |
| Steam Frame (Linux arm64) | A target; compiles, but has only been started under emulation |

## Standing on

The recompiler and runtime come from [WiiCompiled](https://github.com/patchzyy/wiicompiled), and the
*Wii Sports Resort* port from [ResortCompiled](https://github.com/redluigi323/ResortCompiled). See
[Credits](/about/credits).
