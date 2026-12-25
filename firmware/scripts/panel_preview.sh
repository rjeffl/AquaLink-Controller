#!/bin/sh
# Draws the panel's screens to <out-dir>/{overview,control,pages}.png, which the user guide has in
# docs/img as panel-*.png, with the firmware's own code.
# Needs macOS (sips) and the libraries that `pio run -e stamplc` fetches.
#   scripts/panel_preview.sh <out-dir>
set -eu
cd "$(dirname "$0")/.."
out=${1:?usage: panel_preview.sh <out-dir>}
fonts=.pio/libdeps/stamplc/M5GFX/src/lgfx/Fonts/GFXFF
json=.pio/libdeps/stamplc/ArduinoJson/src
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ls src/ui/*.cpp src/logic/*.cpp src/sensors/*.cpp src/config/*.cpp src/log/*.cpp src/clock/*.cpp \
  src/storage/nvs_store.cpp src/storage/events.cpp src/storage/capture.cpp src/comms/droplet.cpp \
  scripts/panel_preview.cpp |
  xargs -P 4 -I {} sh -c 'c++ -std=c++17 -I src -I "$1" -I "$2" -c -o "$3/$(basename "$4" .cpp).o" "$4"' \
    _ "$fonts" "$json" "$tmp" {}
c++ -o "$tmp/preview" "$tmp"/*.o
"$tmp/preview" "$tmp"
for n in overview control pages; do
  sips -s format png "$tmp/$n.bmp" --out "$out/$n.png" >/dev/null
done
