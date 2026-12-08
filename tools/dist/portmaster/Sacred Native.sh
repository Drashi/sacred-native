#!/bin/bash
# PortMaster launcher of Sacred Native (tools/dist/portmaster/README.md). The port carries no game code or data: the
# player copies their Sacred Gold 2.28 installation into sacrednative/gamedata and the game module, exported on a
# computer (sacred-gold --export-handheld), into sacrednative/game-module.

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source $controlfolder/control.txt
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
get_controls

GAMEDIR="/$directory/ports/sacrednative"
CONFDIR="$GAMEDIR/conf"
mkdir -p "$CONFDIR" "$GAMEDIR/profile"
cd "$GAMEDIR"

> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

export XDG_DATA_HOME="$CONFDIR"
export LD_LIBRARY_PATH="$GAMEDIR/libs.${DEVICE_ARCH}:$LD_LIBRARY_PATH"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"

# A message on the screen (PortMaster's helper where it has one) and in log.txt, then back to the menu.
stop() {
  echo "Sacred Native: $1"
  if type pm_message >/dev/null 2>&1; then pm_message "$1"; fi
  sleep 8
  type pm_finish >/dev/null 2>&1 && pm_finish
  exit 1
}

[ "$DEVICE_ARCH" = aarch64 ] || stop "this port needs an aarch64 device (this one is ${DEVICE_ARCH:-unknown})."

game="$GAMEDIR/gamedata"
[ -f "$game/Sacred.exe" ] ||
  stop "copy your Sacred Gold 2.28 installation (the folder with Sacred.exe) into ports/sacrednative/gamedata."

# The game module: built from the player's own Sacred.exe on a computer, for this runtime's sources.
module="$GAMEDIR/game-module/libsacred_game.so"
info="$GAMEDIR/game-module/module.info"
[ -f "$module" ] && [ -f "$info" ] ||
  stop "no game module: on a computer run 'sacred-gold --export-handheld DIR' (Sacred Native bundle) and copy
DIR/sacrednative/game-module into ports/sacrednative."
value() { sed -n "s/^$1=//p" "$2" | head -n1; }
[ "$(value target "$info")" = aarch64-linux ] ||
  stop "the game module in game-module/ is not built for aarch64 handhelds; export it again."
[ "$(value qa "$info")" = 0 ] || stop "the game module in game-module/ is a test (QA) build; export it again."
if [ "$(value abi "$info")" != "$(value abi runtime.info)" ] ||
   [ "$(value source "$info")" != "$(value source runtime.info)" ]; then
  stop "the game module was exported by another Sacred Native version than this port
($(value version runtime.info)); export it again with that version."
fi

# A new profile starts with the handheld's settings: fullscreen at the screen's size, controller on, render scale 1x,
# original textures, 30 FPS (logic and movement keep their speed). The player's own Settings.cfg gives the rest.
profile="$GAMEDIR/profile"
settings="$profile/Settings.cfg"
if [ ! -f "$settings" ]; then
  cr=$'\r'
  if [ -f "$game/Settings.cfg" ]; then
    sed -E -e "s/^FULLSCREEN :[^$cr]*/FULLSCREEN : 0/" -e "s/^SOUND :[^$cr]*/SOUND : 1/" \
           -e "s/^SHOWMOVIE :[^$cr]*/SHOWMOVIE : 1/" "$game/Settings.cfg" > "$settings.tmp"
  else
    printf 'FULLSCREEN : 0\r\nSOUND : 1\r\nSHOWMOVIE : 1\r\nLANGUAGE : US\r\n' > "$settings.tmp"
  fi
  printf 'GAMEPAD : 1\r\nFPS_LIMIT : 30\r\nRENDER_SCALE : 1\r\nTEXTURE_UPSCALE : 0\r\n' >> "$settings.tmp"
  mv "$settings.tmp" "$settings"
fi

# Fonts the game asks for by their Windows names: the port's Liberation faces stand in, then the system's.
export SACRED_FONT_DIRS="$GAMEDIR/fonts:/usr/share/fonts"
export SACRED_FULLSCREEN=1
# LOCPATH (the port's C.UTF-8) only for the game: the firmware's own tools keep their C library's locales.

# gptokeyb only for PortMaster's exit hotkey: the game reads the controller itself.
$GPTOKEYB "sacred-native" &
pm_platform_helper "$GAMEDIR/sacred-native"
[ -f "$profile/sacred-native.log" ] && mv -f "$profile/sacred-native.log" "$profile/sacred-native.log.1"
LOCPATH="$GAMEDIR/locale" ./sacred-native --assets "$game" --profile "$profile" --game-module "$module" \
  > "$profile/sacred-native.log" 2>&1
status=$?
if [ $status -ne 0 ]; then
  echo "sacred-native exited with status $status; last lines of profile/sacred-native.log:"
  tail -n 20 "$profile/sacred-native.log"
fi

pm_finish
