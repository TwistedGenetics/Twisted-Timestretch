#!/bin/sh
# Lays a package out as SXL does before it runs a plugin: every folder made anew, plugin.json and the library copied,
# every other file a link to the "card".   sh stage_sxl.sh <zip> <work folder>   prints the library's path
set -eu
ZIP=$(realpath "$1"); W=$2; rm -rf "$W"; mkdir -p "$W/card" "$W/ram"; W=$(realpath "$W")
python3 -m zipfile -e "$ZIP" "$W/card"
F=$(ls "$W/card"); P="$W/card/$F"; R="$W/ram/$F"
# a second sample, added on the card after staging, to prove the plugin finds the card itself
(cd "$P" && find . -type d) | while read -r d; do mkdir -p "$R/$d"; done
(cd "$P" && find . -type f ! -name plugin.json ! -name '*.so') | while read -r p; do ln -s "$P/$p" "$R/$p"; done
cp "$P/plugin.json" "$P"/*.so "$R/"
[ -d "$P/data/Samples" ] && cp "$P/data/Samples/Test Break 174.wav" "$P/data/Samples/Zed Added Later.wav"
ls "$R"/*.so
