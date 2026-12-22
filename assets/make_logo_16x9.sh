#!/usr/bin/env bash
# 16:9 logo for marth Loot Fix (1920x1080): the banner's helmet and house style recomposed
# as a centred hero above stacked, centred type. Sibling of make_banner.sh.
set -euo pipefail
cd "$(dirname "$0")"
W=1920; H=1080
P052=/usr/share/fonts/opentype/urw-base35/P052-Roman.otf
P052I=/usr/share/fonts/opentype/urw-base35/P052-Italic.otf
CX=960; CY=330; R=200

magick -size ${W}x${H} gradient:'#16181d-#08090b' \
  \( -size ${W}x${H} radial-gradient:'#10262e-#000000' -evaluate multiply 0.9 \) \
  -compose screen -composite base.png

# 2) The figure: a spacesuit bust drawn by make_suit.sh, scaled and placed.
./make_suit.sh >/dev/null
magick base.png \( suit.png -resize 560x560 \) -gravity north -geometry +0+40 -compose over -composite helmet.png

magick helmet.png -gravity north \
  -font "$P052" \
  -fill '#9a8a5e' -pointsize 44 -kerning 22 -annotate +0+630 "m a r t h" \
  -fill '#eae1cb' -pointsize 128 -kerning 8 -annotate +0+688 "LOOT FIX" \
  -fill '#c9a45c' -pointsize 40 -kerning 34 -annotate +6+840 "S T A R F I E L D" \
  -font "$P052I" -fill '#8d939e' -pointsize 30 -kerning 1 \
  -annotate +0+928 "loot what the dead were wearing  —  suits, helmets, packs and clothes" \
  logo-16x9.png
rm -f base.png helmet.png suit.png
echo "wrote logo-16x9.png (${W}x${H})"
