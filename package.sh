#!/usr/bin/env bash
# Packs the launcher for one port: package.sh FOLDER [OUT.tar.gz] [LAUNCHER]
# FOLDER has the port's game.ini and, for its look, theme.ini; the font and pictures that names are packed with it.
# The download is small: the launcher fetches the port's own zip, GE-Proton and umu on the player's PC.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:?usage: package.sh FOLDER [OUT.tar.gz] [LAUNCHER]}
get() { sed -n "s/^[[:space:]]*$2[[:space:]]*=[[:space:]]*//p" "$1" | tail -1 | tr -d '\r' | sed 's/[[:space:]]*$//'; }
[ -f "$dir/game.ini" ] || { echo "$dir has no game.ini" >&2; exit 1; }
exe=$(get "$dir/game.ini" exe); name=${exe%.exe}
[ -n "$name" ] || { echo "$dir/game.ini names no exe" >&2; exit 1; }
out=${2:-$name-XBERecomp-Linux-Proton.tar.gz}
bin=${3:-$here/build/launcher}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
to=$work/$name/data; mkdir -p "$to"              # beside the launcher there is only this, and its log once it has run
install -m 755 "$bin" "$work/$name/$name"
install -m 644 "$dir/game.ini" "$here/LICENSE" "$to/"
art=$(get "$dir/game.ini" steam_art)
if [ -n "$art" ]; then
    [ -f "$dir/$art/make.py" ] || { echo "$dir/game.ini: $art has no make.py" >&2; exit 1; }
    mkdir "$to/$art"
    find "$dir/$art" -maxdepth 1 -type f -exec install -m 644 -t "$to/$art" {} +
fi
if [ -f "$dir/theme.ini" ]; then
    # the font and pictures may be anywhere in the port's repository: in the download they are in data/look
    files='font icon image button_image button_image_lit bar_image bar_image_lit lamp_image lamp_image_lit needle_image field_image'
    grep -vE "^[[:space:]]*(${files// /|})[[:space:]]*=" "$dir/theme.ini" > "$to/theme.ini" || true
    for key in $files; do
        file=$(get "$dir/theme.ini" $key)
        [ -n "$file" ] || continue
        [ -f "$dir/$file" ] || { echo "$dir/theme.ini: $key = $file is not there" >&2; exit 1; }
        mkdir -p "$to/look"
        install -m 644 "$dir/$file" "$to/look/$(basename "$file")"
        printf '%s = look/%s\n' "$key" "$(basename "$file")" >> "$to/theme.ini"
    done
fi
tar -czf "$out" -C "$work" --owner=0 --group=0 "$name"
echo "$out"
