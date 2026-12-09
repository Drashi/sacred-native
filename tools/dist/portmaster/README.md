# Sacred Native for PortMaster (Linux ARM64 handhelds)

Sacred Gold running natively on an ARM64 handheld: the game's own code, translated to ARM64 C and compiled on a
computer from your copy of the game, on Sacred Native's runtime with OpenGL ES 3.0. Experimental; first target the
TrimUI Smart Pro (Cortex-A53, 1 GB, PowerVR GE8300, 1280x720) on Knulli.

This port contains no code and no data of the game. You need your own **Sacred Gold 2.28** (English, the DRM-free
GOG release) and a computer with the Sacred Native bundle of the **same version** as this port (macOS on Apple
Silicon, Linux ARM64 or x86_64).

## Notes

Thanks to Ascaron Entertainment for Sacred. Sacred Native is free software (GPL-3.0-or-later); its translator,
runtime and sources: the Sacred Native repository. "Sacred" is a trademark of its owners; this is an unofficial fan
project.

## Installation

1. Unpack `sacred-native-portmaster-aarch64.zip` into the device's `ports/` folder: `ports/Sacred Native.sh` and
   `ports/sacrednative/`.
2. Copy your Sacred Gold installation (the folder that holds `Sacred.exe`, `granny.dll` and `tincat2.dll`, about
   2 GB) into `ports/sacrednative/gamedata/`.
3. The game module cannot be built on the handheld (translating and compiling it needs several GB of memory). On the
   computer, with the same installation:

   ```sh
   sacred-gold --export-handheld ~/sacred-handheld "/path/to/Sacred Gold"
   ```

   (`./sacred-gold` in the Linux bundle, `"/Applications/Sacred Native.app/Contents/MacOS/sacred-gold"` on macOS;
   the first export takes a few minutes.) Copy `~/sacred-handheld/sacrednative/game-module/` (`libsacred_game.so`
   and `module.info`, about 200 MB) to `ports/sacrednative/game-module/`.
4. Start **Sacred Native** from the Ports menu.

The port checks the module before it starts: it has to be built for aarch64 from the sources of this port's
version (`sacrednative/runtime.info`). After updating the port, export the module again with the matching bundle.
The game checks that it was made from the `Sacred.exe` in `gamedata/`.

## Settings

A new profile (`ports/sacrednative/profile/`, with `Settings.cfg`, the saves and `sacred-native.log`) starts from
your installation's `Settings.cfg` with: fullscreen at the screen's size, the controller on, render scale 1x, the
original textures and a 30 FPS limit (movement and game logic keep their speed at any frame rate). Every option of
Sacred Native's `README.md` works in `profile/Settings.cfg`, for example `FPS_LIMIT : 60` or `SHOW_FPS : 1`. A screen
lower than 768 pixels gets a frame of its shape 768 high (1366x768 on 1280x720), scaled down to the screen, so the
menus, drawn for 1024x768, are shown whole.

A town needs 600 MB and more. On a device with less than 1.5 GB of memory and swap together, the launcher switches
on swap while the game runs and off when it ends: a 512 MB swap file made at the first start (which takes a little
longer), `sacrednative/swapfile`, or `/boot/sacrednative.swap` where the port's file system cannot hold a swap file
(exFAT on Knulli). The file can be deleted when the game is not running; it is made again at the next start.
`SACRED_SWAP_MB=0` in the environment turns it off, another number sets the size.

## Controls

The game reads the controller itself (`GAMEPAD : 1`); buttons as on an Xbox pad:

| Button | Action |
|--|--|
| Left stick | walk; in windows: move the cursor |
| A | attack the nearest enemy in the stick's direction, or use / open / pick up / talk; in menus: choose |
| X | cast the active combat art; in windows: right click |
| Y, B, R1, R2 | combat art slots 1-4 (L2 + A: slot 5); B in menus and windows: back (Esc) |
| L2 + X, Y, B, R1, R2 | weapon slots 1-5 |
| D-pad | potions (up: healing, down: hirelings, left: antidote, right: concentration); in menus: next entry |
| L2 + D-pad | Undead Death / Mentor potion, zoom out / in |
| L1 | hold: stand still; in the inventory: tab |
| Start / Select | game menu / inventory (L2: options / world map) |
| L3 / R3 | hold: item names / overview map |
| L2 + R3 | free cursor in the world |
| Right stick | moves the cursor freely in menus, scrolls in windows |

Typing (a multiplayer name) needs a keyboard; single player does not. PortMaster's exit hotkey closes the game.

## Building the package

On a Linux ARM64 machine with Ubuntu 22.04, or on any machine with Docker (the script then builds
`tools/dist/portmaster/Dockerfile`, Ubuntu 22.04 arm64, and runs itself there):

```sh
tools/dist/portmaster/make_package.sh      # -> dist/sacred-native-portmaster-aarch64.zip
```

The runtime is built with `-DSACRED_GLES=ON` (OpenGL ES 3.0, its entry points looked up through SDL) and without game
code; SDL2, GLES/EGL, libstdc++ and glibc (2.35 or newer) come from the device's firmware. The package carries
FreeType, the pinned LGPL FFmpeg, the Bochs/SoftFloat library, the Liberation fonts and the wide menu pictures.

From a source tree the module is exported with the translator directly (Zig 0.17 or a Linux ARM64 C compiler):

```sh
python3 tools/launcher/build_game.py --assets "/path/to/Sacred Gold" --recipe data/recipe.json.gz \
    --out build/handheld-module --target aarch64-linux --cc "zig cc"
```
