#!/usr/bin/env bash
# Packs the launcher for one port: package.sh GAME.INI [OUT.tar.gz] [LAUNCHER]
# The download is small: the launcher fetches the port's own zip, GE-Proton and umu on the player's PC.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
ini=${1:?usage: package.sh GAME.INI [OUT.tar.gz] [LAUNCHER]}
get() { sed -n "s/^$1[[:space:]]*=[[:space:]]*//p" "$ini" | head -1 | tr -d '\r'; }
exe=$(get exe); name=${exe%.exe}
[ -n "$name" ] || { echo "$ini names no exe" >&2; exit 1; }
out=${2:-$name-XBERecomp-Linux.tar.gz}
bin=${3:-$here/build/launcher}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir "$work/$name"
install -m 755 "$bin" "$work/$name/$name"
install -m 644 "$ini" "$work/$name/game.ini"
install -m 644 "$here/LICENSE" "$work/$name/LICENSE"
tar -czf "$out" -C "$work" --owner=0 --group=0 "$name"
echo "$out"
