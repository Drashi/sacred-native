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

# Swap for the game's run where memory and swap together are below 1.5 GB: a town takes 600 MB and more, and the
# firmware's frontend stays in memory. A swap file (made once, SACRED_SWAP_MB, default 512, 0: none) in the port's
# folder, or in /boot where the port's file system cannot hold one (exFAT through FUSE on Knulli); switched off again
# when the game ends. No zram: its compressed pages take the very memory the kernel and the GPU driver run out of.
# Without swapon (or root) the game just runs without.
total_kb=$(( $(awk '/^(MemTotal|SwapTotal):/ {s += $2} END {print s}' /proc/meminfo) ))
swap_mb=${SACRED_SWAP_MB:-512}
swap_dev=
# Switches on the swap file $1, made first if missing; a place that refused once is marked by $2 and not tried again.
swap_on() {
  [ -f "$2" ] && return 1
  if [ ! -f "$1" ]; then
    command -v mkswap >/dev/null 2>&1 || return 1
    local free_kb
    free_kb=$(df -Pk "$(dirname "$1")" 2>/dev/null | awk 'NR == 2 {print $4}')
    [ "${free_kb:-0}" -gt $(( (swap_mb + 256) * 1024 )) ] || return 1
    echo "Sacred Native: making a ${swap_mb} MB swap file $1 (once)"
    { dd if=/dev/zero of="$1.tmp" bs=1M count="$swap_mb" && chmod 600 "$1.tmp" && mkswap "$1.tmp" &&
      mv "$1.tmp" "$1" && sync; } >/dev/null 2>&1 || { rm -f "$1.tmp"; return 1; }
  fi
  if swapon "$1" 2>/dev/null; then
    swap_dev="$1"
    return 0
  fi
  # Refused by the file system: removed and not made again.
  rm -f "$1"
  touch "$2"
  return 1
}
if [ "$swap_mb" -gt 0 ] && [ "$total_kb" -lt 1500000 ] && command -v swapon >/dev/null 2>&1; then
  swap_on "$GAMEDIR/swapfile" "$GAMEDIR/swapfile.unsupported" ||
    swap_on /boot/sacrednative.swap "$GAMEDIR/boot-swap.unsupported"
  echo "Sacred Native: swap ${swap_dev:-not available}"
fi
swap_off() {
  [ -n "$swap_dev" ] && swapoff "$swap_dev" 2>/dev/null
  swap_dev=
}
trap swap_off EXIT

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

swap_off

pm_finish
