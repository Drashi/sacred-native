# Sacred Native (Linux)

A native port of Sacred Gold. It needs **your own installed copy** of the game (the directory containing `Sacred.exe`);
no game data is part of this download and the installation is only ever read.

## Run

    ./sacred-launcher

To start it from your desktop's application menu instead, add it there once (for your user only, nothing outside your
home directory):

    ./install-desktop-entry.sh               # ~/.local/share/applications/sacred-native.desktop and the logo
    ./install-desktop-entry.sh --uninstall   # removes both again

The entry starts this folder's `sacred-launcher` by its full path: run the script again after moving or replacing
the folder. The launcher's and the game's windows belong to that entry (window class and Wayland app id
`sacred-native`), so the dock or task bar shows them under its icon.

The launcher window finds your installation (or lets you choose its folder), checks that it is Sacred Gold 2.28
(English, the DRM-free GOG release; the Steam release has DRM) and starts the game with **Play**. Its
**Settings** page holds this port's options (display mode, screen size, frame rate limit, the original Sacred look,
render scale, HD textures), each with a line on what
it does; a change is written into the profile's `Settings.cfg` at once. A new profile starts fullscreen at the
display's size, at the display's refresh rate, with render scale 2x and HD textures 2x.

The Language section has independent text and voice choices. **Default** keeps embedded English text or installed
voices respectively. Use **Add...** to import a translated `global.res` or `sound.pak`. Choose its language and press
Import; Sacred Native validates and keeps a private copy in the profile, asks before replacing an existing pack, and
selects it. No manual copying into the game directory is needed. Restart the game after changing a language.
The bundle does not include or download translations.

**First start:** this download contains no code of the game either. The first time you press Play the launcher
translates the game from your own `Sacred.exe`, `granny.dll` and `tincat2.dll` and compiles it (a few minutes, with a
progress bar; about 5 minutes on 6 ARM cores). The result is kept in
`${XDG_DATA_HOME:-~/.local/share}/Sacred Native/game-module` and reused; it is built again only after an update.
The bundle carries what this needs: the translator and its recipe (`source/`: addresses and lengths of the game's
instructions, no byte of the game) and a Python (`python/`, its standard library only). It compiles with your system's C
compiler (`cc`, gcc or clang; `CC=...` picks another). If no suitable compiler is available, it downloads the pinned
Zig automatically into `${XDG_DATA_HOME:-~/.local/share}/Sacred Native/toolchains`. The download is checked by SHA-256
and can be retried after a network failure. No manual compiler installation is needed; an optional offline bundle
includes Zig. An already prepared game module runs offline without checking for a compiler.

From a terminal the same happens with

    ./sacred-gold "/path/to/Sacred Gold"

The path is remembered. Without an argument the launcher tries `$SACRED_GOLD_DIR`, the remembered path and common
locations (`~/GOG Games`, `~/Games`, Wine `drive_c`, Steam, `/opt`), and otherwise prints how to pass it.

For the PortMaster port of the same version (Linux ARM64 handhelds, which cannot build the game module themselves),
`./sacred-gold --export-handheld DIR "/path/to/Sacred Gold"` builds it for aarch64, preparing Zig when needed, and writes
`DIR/sacrednative/game-module/`; copy that folder into the handheld's `ports/sacrednative/`.

* Profile (settings, saves): `${XDG_DATA_HOME:-~/.local/share}/Sacred Native/Sacred Gold` (`--profile DIR` or `$SACRED_PROFILE` to change).
* First run seeds `Settings.cfg` there from the installation's file with `FULLSCREEN : 0`, `SOUND : 1`, `SHOWMOVIE : 1`
  (a minimal file if the installation has none). The launcher's Settings page edits the keys below in it, or edit it
  by hand (the game keeps keys it does not know when it writes the file).
* `GFX32 : 1` and `COMPAT_VIDEO : 1` are set at every start (the engine needs both: 32-bit display modes, films
  scaled to the window); other values for them are replaced.
* Fullscreen: `--fullscreen` (remembered until `--windowed`), or Alt/Option+Enter in the game window. `FULLSCREEN : 1`
  in `Settings.cfg` is converted to `--fullscreen`: the engine has no exclusive DirectDraw fullscreen, so the game runs
  windowed in a window that covers the display. Without `HD_WIDTH`/`HD_HEIGHT` a fullscreen start sets the game
  screen to the display's size (`SACRED_HD_AUTO=0` keeps 1024x768).
* `AUTO_PICKUP : 1` / `SACRED_AUTO_PICKUP=1` (off by default): the hero picks up the loot lying next to it while
  standing or walking, without a click. What it takes follows the game's own pick-up setting in the in-game
  Options (gold, gold and uniques, or everything). Items you drop stay where they are; an item that does not fit
  is tried again once the hero has walked away from it. Single player only, and not on horseback.
* `TOWN_PORTAL : 1` / `SACRED_TOWN_PORTAL=1` (off by default): a town portal. **F7** remembers where the hero stands
  and sends it to the nearest teleporter it has already opened, in the swirl of the Battlemage's Teleport. While a
  portal is stored the teleporters' list has one more entry, "Your portal", which brings the hero back to that spot
  and uses the portal up. F7 again moves the portal, **Shift+F7** removes it. `TOWN_PORTAL_KEY : F5` (F1..F12;
  `SACRED_TOWN_PORTAL_KEY` wins) picks another key; the game never sees that key (F8 and F9 are its quick load and
  quick save). The portal is kept with the save game, in `SAVE/GAMExx.portal` beside it. Single player only.
* `HORSE_KEY : G` / `SACRED_HORSE_KEY=G` (A..Z or F1..F12; off by default): a key for the horseshoe under the hero's
  portrait. Next to the horse the hero mounts or dismounts, from farther away the hero calls it. The game sees the key
  too, so pick one it does not use.
* `AUTOSAVE_MINUTES : 10` / `SACRED_AUTOSAVE_MINUTES=10` (1..120; off by default): saves the game after that many
  minutes of play since the last save or load. It waits while an enemy is on the screen, a window is open or a
  cinematic plays. Three saves take turns (`GAME97` to `GAME99`, named AUTOSAVE in the load window); your own saves are
  never written over, nor an autosave you saved over yourself. Single player only.
* `ITEM_COMPARE : 1` / `SACRED_ITEM_COMPARE=1` (off by default): the tooltip of an item the hero can wear ends with what
  would change against the one worn now, better in green, worse in red. A range counts as its middle. Where several
  worn items could make room (rings, two weapons), it is the one the item improves on most. The shield a two-handed
  weapon displaces is not counted.
* `QUEST_RUNES : 1` / `SACRED_QUEST_RUNES=1` (off by default): the rune a quest gives follows the hero's build. Each
  rune of the class weighs the level the hero has read its art to plus one, so an art at level 9 comes ten times as
  often as one the hero has not learned, which still comes with its original chance. An art at its highest level
  weighs 1. Runes from enemies and chests are unchanged. `SACRED_QUEST_RUNES=trace` logs each draw to
  `sacred-native.log`. Single player only.
* `FIX_BUGS : 1` / `SACRED_FIX_BUGS=1` (off by default): fixes of the original game's bugs. Quest rewards
  give runes of the hero's own class. The original's lists give the Wood Elf the Battle Mage's Cataract of
  Agility, the Battle Mage the Wood Elf's Companion of the Woods and the Seraphim's Strength of Faith, the Seraphim
  the Battle Mage's Lightning Strike and the Dark Elf the Wood Elf's Call of the Ancestors (runes the hero cannot
  read), and never those runes, nor the Seraphim's Light, to their own class. And for an object whose
  animation it cannot read the original saves a stale value; an absurd speed loaded from it made some chests vanish
  (their bones turned to NaN). Such values are no longer saved, and on load the animation starts as a new object's
  does. The Riddle in the Desert can give a quest item without a name, after which the original's quest log takes no
  quest item of any quest; it takes them again, in saves that already hold such an item too. The
  pictures of the hero's weapons in the circles at the bottom no longer vanish after loading a save. A click on the
  ground while the hero performs a combat art or a spell is no longer lost, which left the hero standing until the
  next click even with the button held: the hero walks there right after it. Single player only.
* `PERSIST_REGION_KILLS : 1` / `SACRED_PERSIST_REGION_KILLS=1` (off by default): the regions' enemy counters (Tab,
  after the region's name; below 1000 the region's quest appears) are kept with the save game, in
  `SAVE/GAMExx.regionkills` beside it, instead of starting over each time the game starts or goes back to the main
  menu. Each hero keeps its own counters; a save without that file starts every region over. Single player only.
* `SHARED_STASH : 1` / `SACRED_SHARED_STASH=1` (off by default): a stash shared by all heroes of the profile. The
  stash window in town gets a round button above its top left corner: one person while it shows the hero's own
  stash, two people while it shows the shared one; a click switches. Items go in and out as in the hero's own stash
  (drag and drop, Shift and click); quest items stay with the hero. The shared stash is kept in
  `SAVE/shared_stash.bin` (written after every change, the previous one kept as `shared_stash.bin.bak`), never in a
  save game. An item taken out belongs to the hero and goes with the hero's save, so loading an older save brings
  back what the hero had then and an item can exist twice. The button's picture is made at start from the game's
  own textures into `shared-stash-texture03.pak` in the profile; the installation is not changed.
  `SACRED_SHARED_STASH=trace` logs what it does to `sacred-native.log`. Single player only.
* `GAMEPAD : 1` / `SACRED_GAMEPAD=1` (off by default): play with a game controller (Xbox, PlayStation, Switch and
  others SDL knows). Mouse and keyboard keep working beside it. Buttons are named as on an Xbox pad; "LT +" means
  with the left trigger held.
  * In the world: the **left stick** walks toward where it points. **A** attacks the nearest enemy in the stick's
    direction (the right stick's when it is pushed) while held and goes on to the next one; with no enemy near it
    uses, opens, picks up or talks to the nearest thing, and with nothing near it attacks in place. **X** casts the
    active combat art at the nearest enemy. **Y, B, RB, RT**: combat art slots 1-4 (LT + A: slot 5). LT + X, Y, B,
    RB, RT: weapon slots 1-5. **D-pad**: healing potion (up), heal hirelings (down), antidote (left), concentration
    (right); LT + up / down: Undead Death / Mentor potion, LT + left / right: zoom out / in. **LB** held: stand
    still. **Start**: game menu (LT: options). **Back**: inventory (LT: world map). **L3** held: show item names
    (LT + L3: collect all). **R3**: overview map on / off. **LT + R3**: a free cursor in the world on / off.
  * Menus, the game menu, message boxes, the portal list and NPC dialogs: the **D-pad** or the **left stick** jumps
    between the entries and the cursor starts on the first one (a message box's OK, the first town); **A** chooses,
    **B** goes back (Esc), the right stick moves the cursor freely. **Start** is Enter in the start menu and closes
    the game menu.
  * Windows in game (inventory, traders, chests, maps): the **left stick** moves the cursor, the **D-pad** moves it
    by one inventory cell, **LB / RB** switch the inventory's tabs, **LT / RT** jump between the open windows
    (backpack, equipment, statistics; each keeps where the cursor was), the right stick scrolls. **A / X** are the
    left / right mouse button, **B** closes (Esc).
  * Movies: **A**, **B** or **Start** skips.
* With several displays the game runs on the one under the mouse pointer when it starts (its size is used for the
  fullscreen game screen). `DISPLAY : 2` in `Settings.cfg` (or `SACRED_DISPLAY=2`) picks a display by number
  instead; the log lists them as `SACRED_DISPLAY_LIST` lines.
* `LEGACY_UI : 1` in `Settings.cfg` switches to the original Sacred look: its UI skin (bronze frames with vines,
  in the menus and in game), menu art (sunlit gate main menu, character select cave, dwarven hall behind the
  options) and menu music (`MUSIC_MENU.mp3`)
  instead of the Underworld skin, art and `MENU_ADDON.mp3`.
  The original character-select backdrop has no places for the two Underworld classes; a repainted 1024x768 PNG can
  replace it: `python3 tools/legacy_char_pak.py GAME BACKDROP.png PROFILE` writes `PROFILE/PAK/texture03.pak`
  (delete it to go back). The art is in every Sacred Gold installation; Gold only disabled it.
* Log: `<profile>/sacred-native.log` (previous run: `.log.1`). No QA, evidence or HLE-trace output unless requested:
  engine options go after `--`, e.g. `sacred-gold GAME -- --hle-trace` or `-- --evidence DIR`.

## Graphics

The renderer needs an OpenGL 3.3 core context. The game tries core 3.3, core 3.3 forward-compatible and core 4.1;
if the driver offers none of them it restarts itself once with Mesa software rendering (llvmpipe) and logs one line
starting with `SACRED_GL`. Software rendering is slow on weak CPUs; fix the GL driver for full speed.

Optional, off by default (`Settings.cfg` key, or the environment variable, which wins; a directory may be in quotes
and may start with `~/`, and a relative one is read from the working directory, so give a full path):

* `RENDER_SCALE : 2` / `SACRED_RENDER_SCALE=2` (1..4): the 3D scene and the screen are rendered at k times the game
  resolution and filtered down to the window (sharper models and edges; k*k times the GPU fill cost).
  (`HIDPI : 0` / `SACRED_HIDPI=0` is for macOS, where scale 2 or more asks for a drawable in the display's pixels;
  Linux ignores it.)
* `TEXTURE_PACK : DIR` / `SACRED_TEXTURE_PACK=DIR`: replacement textures. A PNG named `<w>x<h>_<FORMAT>_<hash>.png`
  (or `<hash>.png`, in any subdirectory) replaces the game texture with that content hash; it must be an integer
  multiple of the original size (e.g. 512x512 for a 256x256 texture), same factor on both axes.
* `TEXTURE_UPSCALE : 2` / `SACRED_TEXTURE_UPSCALE=2` (2..4): the same as a full pack built by
  `tools/textures/texture_pack_build.py` (Lanczos, atlas-safe, byte for byte the same images), made by the engine
  from the game's own textures when they are first used, on background threads (about 10 ms per texture), so no
  pack needs to be built or stored. A texture shows in its original size for the frame or two until its upscale is
  ready. Pack files win where both exist. The first start reads the game's texture paks for the list of textures
  to upscale (about 10 s in the background); the list is kept in the profile (`texture-upscale.index`). Use it with
  `RENDER_SCALE : 2`, which is what makes the larger textures visible.
* `SACRED_TEXTURE_DUMP=DIR` writes every distinct game texture once under that name, as the starting point for a pack.
* `MENU_BACKGROUNDS : DIR` / `SACRED_MENU_BACKGROUNDS=DIR` (HD mode): wide pictures for the screens the game draws
  at 1024x768 (menus, loading screens). In HD mode those screens are scaled to the window height; without pictures
  the sides stay black. One PNG per screen, named `options-sacred.png`, `options-underworld.png`, `saveload.png`
  (the save and load window, the same in both looks), `charselect-sacred.png`, `charselect-underworld.png`,
  `main-sacred.png`, `main-underworld.png` (the `-sacred` ones with `LEGACY_UI : 1`), `loading-<bitmap>.png` for
  `PAK/<bitmap>.bmp` (e.g. `loading-loadinguw00.png`), `worldmap.png` and `network.png` (the multiplayer lobby and
  account windows; when the directory holds split pictures, one is made from their stone background, mirrored):
  any height (768 or a multiple), wider than 4:3, with the original screen unchanged in the middle; or as a pair
  `<screen>.sides.png` + `<screen>.mask.png`
  holding only the pixels that differ from the game's screen, which the engine fills in from your `texture.pak`
  (`tools/menu/split_backgrounds.py`; the bundle's `menu-backgrounds/` holds such pairs for every screen but the
  world map, and the launcher uses them whenever the screen size is not the original)
  (the picture may blend into its new sides near the old 4:3 border: the game's own background is taken from the
  picture too). The main menu and the character select are drawn on a canvas as wide as the window (up to 1836x768):
  their picture is the foreground, with alpha where the live sky and water show through (the sky and the water then
  reach across the whole window; where the picture paints the water under its holes as the game shows it, that
  painting continues the water at the sides); without one only the original middle is shown. The bundle's pictures
  were made for this project from the game's screens; to use your own, put them in another directory and name it
  here. The log lists what was found (`MENU_BACKGROUNDS ...`), and says so when
  the directory cannot be opened, holds no usable picture or links to pictures that are not there (a link with a
  relative target breaks when it is copied elsewhere: copy the pictures themselves), or when HD mode is off.
* `FPS_LIMIT : 120` / `SACRED_FPS_LIMIT=120` (30..240, or `auto` for the display's refresh rate): the frame rate cap,
  60 as in the original when unset. Movement, animation and game logic are timed, so they keep their speed; the
  frame-counted timeouts, the day/night clock and one weather drift are corrected for the new rate. A network game
  stays at 60. Only the game's own limiter paces the frames unless `Settings.cfg` sets `WAITRETRACE` (1..8: wait that many
  ticks of the frame rate clock per frame, which rounds every frame up to the next tick).
* `SHOW_FPS : 1` / `SACRED_SHOW_FPS=1`: a frame rate counter (frames presented per second, updated twice a second)
  in the top-left corner of the game's image; off by default, also on the launcher's Settings page. Screenshots
  taken by the runtime leave it out.

## Contents and dependencies

* `sacred-launcher` (window), `sacred-gold` (terminal), `sacred-native` (the runtime; it loads the game module built
  on your machine), `install-desktop-entry.sh`, `lib/` (see `lib/BUNDLED_LIBRARIES.txt`), `source/`, `python/`, optional `zig/`,
  `menu-backgrounds/`, `icons/` (the logo), `desktop/` (the desktop entry's template), `tools/`, `licenses/`.
* Bundled: FFmpeg (LGPL, WMV/WMA only), SDL2 (zlib), FreeType (FTL), the Bochs softfloat library (LGPL-2.1+), optional Zig (MIT)
  and CPython (PSF) for the first-start build.
* From the system: glibc, libstdc++, zlib and the usual desktop libraries (OpenGL/EGL, X11 or Wayland, PulseAudio or
  ALSA). Headless systems may need `libgl1 libpulse0 libasound2 libdecor-0-0 libsamplerate0`.
  The x86_64 bundle is built against Ubuntu 22.04: it needs glibc 2.35 and the libstdc++ of GCC 12 or newer (Ubuntu
  22.04, Debian 12, Fedora 36, Linux Mint 21 and later).

FFmpeg is linked dynamically: `lib/libav*.so.*` and `lib/libsw*.so.*` can be replaced by your own build of the same
sonames. Its source and the script that built these libraries are in `licenses/` (`ffmpeg-*.tar.xz`,
`ffmpeg-build.sh`).
