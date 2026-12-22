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

magick base.png \
  \( -clone 0 -fill none -stroke '#5fd3ff' -strokewidth 18 \
     -draw "circle $CX,$CY $CX,$((CY-R))" -blur 0x15 \) -compose screen -composite \
  -stroke none -fill 'rgba(40,52,64,0.85)' -draw "circle $CX,$CY $CX,$((CY-R))" \
  -fill 'rgba(95,211,255,0.30)' -draw "ellipse $((CX+14)),$((CY-10)) 142,94 0,360" \
  -fill none -stroke '#8fe4ff' -strokewidth 3.4 -draw "ellipse $((CX+14)),$((CY-10)) 142,94 0,360" \
  -stroke '#e8c87e' -strokewidth 4 -draw "circle $CX,$CY $CX,$((CY-R))" \
  -stroke '#c9a45c' -strokewidth 4.5 -draw "ellipse $CX,$((CY+R-10)) 128,24 0,180" \
  -stroke none -fill '#f4dfa8' -draw "circle $((CX-R+32)),$((CY-36)) $((CX-R+32)),$((CY-24))" \
  -fill 'rgba(230,250,255,0.85)' -draw "translate $((CX+72)),$((CY-62)) rotate 35 rectangle -7,-32 7,32" \
  helmet.png

magick helmet.png -gravity north \
  -font "$P052" \
  -fill '#9a8a5e' -pointsize 44 -kerning 22 -annotate +0+630 "m a r t h" \
  -fill '#eae1cb' -pointsize 128 -kerning 8 -annotate +0+688 "LOOT FIX" \
  -fill '#c9a45c' -pointsize 40 -kerning 34 -annotate +6+840 "S T A R F I E L D" \
  -font "$P052I" -fill '#8d939e' -pointsize 30 -kerning 1 \
  -annotate +0+928 "loot what the dead were wearing  —  suits, helmets, packs and clothes" \
  logo-16x9.png
rm -f base.png helmet.png
echo "wrote logo-16x9.png (${W}x${H})"
