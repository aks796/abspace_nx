<div align="center">

<img src="launcher/icon.jpg" alt="Angry Birds Space" width="160">

# abspace_nx

**Angry Birds Space HD on Nintendo Switch**

An unofficial Nintendo Switch wrapper for the Android version of
**Angry Birds Space HD**.

[![Switch](https://img.shields.io/badge/Nintendo_Switch-Homebrew-E60012?style=for-the-badge&logo=nintendoswitch&logoColor=white)](#)
[![Version](https://img.shields.io/badge/Version-1.1.0-4C8BF5?style=for-the-badge)](#)
[![AArch32](https://img.shields.io/badge/AArch32-32--bit-6A1B9A?style=for-the-badge)](#)

</div>

---

## About

`abspace_nx` is a native wrapper that runs the 32-bit ARM Android build of
**Angry Birds Space HD** on Nintendo Switch. It loads the game's own
`libAngryBirdsSpace.so` (Rovio's Fusion engine, Lua 5.1 and Box2D) and
recreates the Android, JNI, libc, audio, input and graphics services it
expects under Horizon OS. The program runs in AArch32 mode, like the game's
code, and is built with devkitARM and libnx32.

This release targets **Angry Birds Space HD 2.2.14** for Android
(`com.rovio.angrybirdsspaceHD`, version code 221400, armeabi-v7a). It ships no
game code and no game data: you supply the APK of a copy you own, and the
wrapper reads everything from it.

Additions over the Android version:

* Controller support for levels and menus, and a hand cursor.
* The shop is free, the Froot Loops Bloopers episode (US-only on phones) is
  available, and so is Eggsteroid S, the Eggsteroids level that only Samsung
  phones had.
* The game's web links open popups about their topic, with the linked videos
  streamed from YouTube when the console is online. Links that went to NASA's
  web pages (the Mars rovers, Deep Impact, Dawn, OSIRIS-REx, Orion) play
  NASA's own videos.
* The two worlds of [Angry Birds Orbital Escapade](https://gamejolt.com/games/OrbitalEscapade/1016788)
  by ShadowBird81, Vege-toids and Omelettification, as two more planets when
  the mod is on the SD card.

---

## Controls

**R** switches between the two control schemes in a level. In the menus, the
stick or D-Pad moves between buttons and the right stick brings out the hand
cursor. The touchscreen works as on a phone.

| Input | Level | Menus |
| --- | --- | --- |
| **Left Stick** | Pull back and aim | Move between buttons |
| **D-Pad** | Fine aim while pulling back; camera to slingshot or target | Move between buttons |
| **A** | Launch, use the bird's power | Press |
| **B** | Let go of the bird | Back |
| **Right Stick** | Move the camera; up/down zoom | Hand cursor |
| **L** | Camera: slingshot or target | Previous page |
| **R** | Switch control scheme | Next page |
| **ZL / ZR** | Zoom out / in | Previous / next page |
| **X (hold)** | Restart the level | |
| **Y** | The game's camera; again at the slingshot: the starting zoom | |
| **-** | Open or fold the power-ups bar; hold: Space Eagle | |
| **+** | Pause, resume | Resume |

Cursor controls (Angry Birds Reloaded style), after **R** in a level:

| Input | Action |
| --- | --- |
| **Left Stick** | Move the hand |
| **A / ZL / ZR** | Touch (hold to drag) |
| **B** | Back |
| **L** | Hand to the middle |
| **+** | Show or hide the hand |
| **-** | Gyro pointing on or off |
| **D-Pad Up / Down** | Hand speed |
| **USB mouse** | Moves the hand, left button touches |

The left stick pulls the bird the way it points, as in Angry Birds Trilogy,
and a full push is full power. **A** launches at once. Letting go of the stick
(or **B**) puts the bird back, and the camera stays where it is while you aim.
For a power used at a spot (the Lazer bird's dash), a small hand comes out at
the bird: once the stick is back in the middle, move it with the left stick and
press **A** to use the power there.

In the menus, **A** pushes the button in while it is held and the game acts
when it is let go, as under a finger. Holding the stick or D-Pad moves faster
the longer it is held. **B** on the pause page goes back to the level. The
Eggsteroids open on their first page when you come from the planets.

One Joy-Con held sideways works as well: its four buttons are A, B, X and Y,
SL and SR are L and R, its + or - pauses, and pressing the stick in zooms out.
It has no right stick, D-Pad or second +/- button: the camera is moved with
**L** and **Y**, and the power-ups and the Space Eagle are opened from the
touchscreen.

In the 32-bit NRO, holding **+** and **-** together for a second closes the
game and goes back to sphaira (or to the HOME menu, from its icon).

Holding the stick on the planet screen keeps the planets turning, faster the
longer it is held. Videos in the popups: **A** pause, **B** stop, left stick
or D-Pad 10 seconds back or forward.

---

## Build

### Requirements

* Docker
* [android32](https://github.com/aks796/android32), the runtime shared by the
  32-bit ports, at `runtime/` (a git submodule: `git clone --recursive`)
* `ghcr.io/vita2hos/devcontainer/vita2hos` (devkitARM and libnx32) for the
  32-bit program
* `devkitpro/devkita64` for the launcher
* [libnx32](https://github.com/aks796/libnx32) 4.12.0 or newer, the 32-bit
  libnx. The build finds its `prefix/` next to this folder
  (`../libnx32/prefix`), or where `DCR_LIBNX32` says
* [mesa32](https://github.com/aks796/mesa32), Mesa and libdrm_nouveau: its
  `lib/` and `include/` copied into `portlibs32/`
* The FFmpeg 7.1.1 source, for the video decoders (optional)

libnx32 and mesa32 have prebuilt releases, which work as well as building them.

Build the libraries once. mbedTLS comes from the tarball in `tools/mbedtls/`;
FFmpeg reads an unpacked ffmpeg-7.1.1 (`FFMPEG_SRC` names it):

```bash
tools/mbedtls/build.sh
FFMPEG_SRC=/path/to/ffmpeg-7.1.1 tools/ffmpeg/build.sh
```

Compile the 32-bit program (`abspace_nx.nsp`) and the launcher
(`launcher/abspace_nx.nro`, which carries the program in its RomFS), or the
game as a 32-bit NRO (`abspace_nx.nro`):

```bash
./build.sh
launcher/build.sh
./build.sh nro
```

Or build all three and lay out both SD cards, `SD_CARD/` (the launcher) and
`SD_CARD_NRO/` (the 32-bit NRO), with their zips:

```bash
tools/package_sd.sh
```

`tools/verify_lua_api.py` checks an APK against the Lua addresses the
controller bridge uses. `tools/orbital/setup.sh` builds a host test of the
Orbital Escapade code against the game's own scripts. See `NOTES.md` for the
library changes and porting notes.

---

## Running

Requirements: a Switch with Atmosphère and sphaira.

There are two downloads. Both run the same game from the same folder, with
the same saves:

* `abspace_nx.zip`: a launcher NRO, which installs the game program for its
  forwarder's icon. It works with any sphaira.
* `abspace_nx_nro.zip`: the game itself as a 32-bit NRO. It needs a sphaira
  that runs 32-bit NROs (hbl32), and then starts from sphaira's Homebrew list
  or from a forwarder, with no launcher.

### The launcher

Create this folder on the SD card and put both files in it:

```text
sd:/switch/abspace_nx/
├── abspace_nx.nro
└── com.rovio.angrybirdsspaceHD_2.2.14.apk
```

The APK's file name does not matter. The wrapper picks the APK that holds the
game's library and renames it `game.apk`. A newer APK copied in later takes
its place, and the old one is kept as `game.apk.previous`.

1. In sphaira: **Homebrew > Angry Birds Space > Install Forwarder**.
2. Launch the new **Angry Birds Space** icon on the HOME menu. The first
   launch installs the game program for that icon (an ExeFS override in
   `sd:/atmosphere/contents/`), restarts, and unpacks the game's library from
   the APK. It shows its progress on screen.

hbloader is 64-bit, so here the NRO is a launcher that installs the 32-bit
game program for its forwarder's icon.

To update, replace `abspace_nx.nro`. The game installs the newer build itself
and restarts. To undo, delete the `exefs.nsp` the launcher wrote.

Updating from a build that used `sd:/switch/abspace/`: copy `abspace_nx.nro`
into that old folder and start the game from its usual icon. It updates
itself, then moves the APK, settings, saves, videos and mod into
`sd:/switch/abspace_nx/`. The old `AngryBirdsSpace.nro` stays behind.

### The 32-bit NRO

Put `abspace_nx.nro` and the APK in `sd:/switch/abspace_nx/` as above.

1. Start **Angry Birds Space** from sphaira's Homebrew list. For a HOME menu
   icon: **Homebrew > Angry Birds Space > Install Forwarder**.
2. The first start unpacks the game's library from the APK, with its
   progress on screen.
3. Hold **+** and **-** for a second to close the game and go back to sphaira.

To update, replace `abspace_nx.nro`.

Moving from the launcher: delete the old version in sphaira (1.1.3 or newer)
with **Homebrew > Angry Birds Space > Options > Delete**, and say yes to
deleting its forwarder. That removes the old NRO, its `exefs.nsp` and its icon.
Then copy the new `abspace_nx.nro` into `sd:/switch/abspace_nx/`. The APK,
settings and saves stay where they are.

If the new NRO was already copied over the old one, the old icon still starts
the old version. Delete its `exefs.nsp` in sphaira under **Homebrew Options >
32-bit Programs**, then install the forwarder again.

### Angry Birds Orbital Escapade

Download the mod from [Game Jolt](https://gamejolt.com/games/OrbitalEscapade/1016788),
extract it on a computer, and copy its `data` folder (or the whole extracted
folder) into `sd:/switch/abspace_nx/`. The wrapper finds the mod by its
contents. Its two worlds appear after Danger Zone, with the mod's prototype
birds in those worlds only.

The mod is the whole PC game (137 MB). After the first launch with it, the
wrapper removes the files its two worlds do not use, leaving about 22 MB.

### Files

```text
sd:/switch/abspace_nx/
├── abspace_nx.nro
├── game.apk
├── config.ini
├── libAngryBirdsSpace.so
├── classes.txt
├── data/
├── videos/
├── debug.log
└── crash.log
```

Settings live in `config.ini`, which is written on the first launch and
explains each option in place. Saves live in `data/files/`. Offline copies of
the linked videos go in `videos/` (see `videos/README.txt`).

---

## Status

Levels, menus, controller and touchscreen input, audio, the free shop, the
Froot Loops Bloopers episode, the link popups with streamed videos, and the
Orbital Escapade worlds work on hardware.

Rovio's online services are offline: accounts, cloud saves, news and ads do
not work, and the prompt asking you to rate the game is turned off. The mod's
changes to the PC game's own levels are not used.

Streamed videos start in 720p. YouTube now serves 720p only for about the
first minute of a video, so after that, or as soon as you skip back or
forward, the video carries on from its 360p version, which plays and seeks
to the end.

The wrapper is built for **Angry Birds Space HD 2.2.14** for Android,
armeabi-v7a. Other versions have not been tested. With another version the
controller bridge turns itself off, and only the touchscreen and the hand
cursor work.

---

## Credits

**Angry Birds Space Nintendo Switch port**: aks796

**Angry Birds Space**: Rovio Entertainment

**Angry Birds Orbital Escapade**: ShadowBird81,
[gamejolt.com/games/OrbitalEscapade/1016788](https://gamejolt.com/games/OrbitalEscapade/1016788)

The 32-bit toolchain and libnx32 come from
[vita2hos](https://github.com/xerpi/vita2hos) by xerpi. The `.so` loader
derives from the open-source Switch loader work by Andy Nguyen
(TheOfficialFloW) and fgsfds. The cursor controls follow the Switch port of
Angry Birds Reloaded.

The videos are streamed from YouTube: the Rocket Science Show, NASA's "Angry
Birds in Space" and "Driving Miss Curiosity", the launch trailer, and Angry
Birds Toons.

Built with devkitPro, libnx, Mesa, FFmpeg, Mbed TLS and miniz. See `LICENSE`.

---

## Contributing

Bug reports and tested improvements are welcome. Include the build number,
steps to reproduce, and `debug.log`, `config.ini` and, if the game closed by
itself, `crash.log` from the game folder.

---

## Disclaimer

This is an unofficial fan project and is not affiliated with, sponsored by or
endorsed by Nintendo or Rovio Entertainment. Angry Birds and all related
characters and trademarks belong to Rovio Entertainment.

No game code or data is included. You need your own copy of the game's APK.
