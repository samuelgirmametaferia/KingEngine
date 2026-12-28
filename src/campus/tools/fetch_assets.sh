#!/bin/sh
# Optional CC0 assets from Poly Haven (https://polyhaven.com/license). The scene is
# complete without them. Downloads about 6 MB into build/assets/ (raw) and
# assets/campus/ (used at run time) and writes assets/campus/CREDITS.md.
# Set campus.textureDirectory to assets/campus before Build, and pass the .hdr files
# to BakeEnvironmentFromHdr.
set -e
root=$(cd "$(dirname "$0")/../../.." && pwd)
raw="$root/../../build/assets"
out="$root/assets/campus"
mkdir -p "$raw" "$out"
credits="$out/CREDITS.md"
printf '# Campus assets\n\nAll from Poly Haven, licence CC0 1.0.\n\n| File | Source |\n|---|---|\n' > "$credits"

get() { # target-name url page
  [ -s "$raw/$1" ] || curl -fL --retry 3 -m 600 -o "$raw/$1" "$2"
  cp "$raw/$1" "$out/$1"
  printf '| %s | %s |\n' "$1" "$3" >> "$credits"
}
tex() { # name slug
  get "$1.jpg" "https://dl.polyhaven.org/file/ph-assets/Textures/jpg/1k/$2/$2_diff_1k.jpg" "https://polyhaven.com/a/$2"
}
hdri() { # name slug
  get "$1.hdr" "https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/1k/$2_1k.hdr" "https://polyhaven.com/a/$2"
}

tex stone sandstone_blocks_08
tex bark bark_brown_02
tex paving concrete_floor_02
tex granite granite_tile
tex grass leafy_grass
tex bronze rusty_metal_02
hdri day kloofendal_48d_partly_cloudy_puresky
hdri dusk qwantani_dusk_2_puresky
echo "done: $out"
