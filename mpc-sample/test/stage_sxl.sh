#!/bin/sh
# Lays a package out as SXL does before it runs a plugin: the zip on a "card", and in RAM every folder made anew,
# plugin.json and the library copied, every other file a link to the card. Also puts sample folders on the card.
#   sh stage_sxl.sh <zip> <work folder>   prints the library's path
set -eu
ZIP=$(realpath "$1"); W=$2; rm -rf "$W"; mkdir -p "$W/card/SXL/VST2 Plugins" "$W/ram"; W=$(realpath "$W")
python3 -m zipfile -e "$ZIP" "$W/card/SXL/VST2 Plugins"
F=$(ls "$W/card/SXL/VST2 Plugins"); P="$W/card/SXL/VST2 Plugins/$F"; R="$W/ram/$F"
(cd "$P" && find . -type d) | while read -r d; do mkdir -p "$R/$d"; done
(cd "$P" && find . -type f ! -name plugin.json ! -name '*.so') | while read -r p; do ln -s "$P/$p" "$R/$p"; done
cp "$P/plugin.json" "$P"/*.so "$R/"
if [ -d "$P/data/Samples" ]; then
    T="$P/data/Samples/Test Break 174.wav"
    cp "$T" "$P/data/Samples/Zed Added Later.wav"          # added on the card after staging
    mkdir -p "$W/card/Samples/Drums/Snares" "$W/card/Samples/Drums/Many" "$W/card/Samples/Empty" "$W/card/Tune_[ProjectData]" "$W/card/.hidden"
    cp "$T" "$W/card/Samples/Drums/Snares/Snare A.wav"; cp "$T" "$W/card/Samples/Drums/Snares/snare b.WAV"
    cp "$T" "$W/card/Samples/Drums/Snares/._Snare A.wav"   # what macOS leaves on cards
    for i in $(seq 10 79); do ln "$T" "$W/card/Samples/Drums/Many/Hit $i.wav"; done
    cp "$T" "$W/card/Tune_[ProjectData]/Pad 01.wav"
    printf 'not a wav at all, just text' > "$W/card/Samples/Broken.wav"
    cp "$T" "$W/card/Loose.wav"; cp "$T" "$W/card/.hidden/No.wav"
fi
ls "$R"/*.so
