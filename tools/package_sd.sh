#!/bin/sh
# package_sd.sh -- assemble the two SD cards (and their zips) for a Switch.
#
#   tools/package_sd.sh [path/to/your/AngryBirdsSpaceHD.apk]
#
# Builds the wrapper, the launcher and the 32-bit NRO, then lays out what goes
# on the card, two ways:
#   SD_CARD/      the launcher: switch/abspace_nx/abspace_nx.nro, which
#                 installs the game program for its forwarder's icon (any
#                 sphaira)
#   SD_CARD_NRO/  the 32-bit NRO: switch/abspace_nx/abspace_nx.nro is the game
#                 itself (a sphaira that runs 32-bit NROs)
# Each also has README_FIRST.txt, switch/abspace_nx/videos/README.txt (where
# the tiny planets' videos go) and orbital/README.txt (where the Orbital
# Escapade mod's data folder goes; the mod is not included). An APK path puts
# your own copy in both, under its own name (for a test; never in a release).
# Only switch/ and README_FIRST.txt are rebuilt: hardware logs kept in
# SD_CARD*/debug/ stay. The zips hold switch/ and README_FIRST.txt.
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"
./build.sh
./build.sh nro
launcher/build.sh
if [ -n "$1" ]; then
  python3 tools/verify_lua_api.py "$1" || echo "(the game will run with touch and the pointer only)"
fi

# lay_out <card> <the NRO> <README_FIRST>
lay_out() {
  rm -rf "$1/switch" "$1/README_FIRST.txt" "$1.zip"
  mkdir -p "$1/switch/abspace_nx/videos" "$1/switch/abspace_nx/orbital"
  cp "$2" "$1/switch/abspace_nx/abspace_nx.nro"
  cp "$3" "$1/README_FIRST.txt"
  cp sd/VIDEOS.txt "$1/switch/abspace_nx/videos/README.txt"
  cp sd/ORBITAL.txt "$1/switch/abspace_nx/orbital/README.txt"
  if [ -n "$APK" ]; then
    cp -p "$APK" "$1/switch/abspace_nx/$(basename "$APK")"
  fi
  (cd "$1" && zip -qr "../$1.zip" switch README_FIRST.txt)
}
APK="$1"
lay_out SD_CARD launcher/abspace_nx.nro tools/README_FIRST.txt
lay_out SD_CARD_NRO abspace_nx.nro tools/README_FIRST_NRO.txt
echo "build $(cat abspace_nx.build): SD_CARD.zip (launcher) and SD_CARD_NRO.zip (32-bit NRO) ready"
