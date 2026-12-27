#!/bin/sh
# Builds and runs the offline preview. Usage: preview.sh [outdir] [width] [view ...]
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
bin="${TMPDIR:-/tmp}/campus_preview"
out=${1:-$root/build/campus_previews}
mkdir -p "$out" "$(dirname "$bin")"
${CXX:-clang++} -std=c++17 -O2 -ffast-math -I"$here/stubs" -I"$root/src" \
  "$here/preview.cpp" "$here/../campus.cpp" "$here/../props.cpp" "$here/../landmarks.cpp" "$here/../life.cpp" "$here/../model.cpp" "$here/../env.cpp" -o "$bin" -lpthread
[ $# -gt 0 ] && shift
"$bin" "$out" "$@"
for f in "$out"/*.ppm; do
  [ -e "$f" ] || continue
  if command -v ffmpeg >/dev/null; then ffmpeg -loglevel error -y -i "$f" "${f%.ppm}.png" && rm "$f"; fi
done
