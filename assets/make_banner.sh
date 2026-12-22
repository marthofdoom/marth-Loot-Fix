#!/usr/bin/env bash
# Nexus banner for marth Loot Fix (1300x372).
# Motif: a spacesuit helmet with a glowing visor — what the body wore is yours to take.
# House style matches the sibling overhauls (dark ground, gold type, P052): only the motif,
# the accent (visor cyan) and the copy differ.
set -euo pipefail
cd "$(dirname "$0")"
W=1300; H=372
P052=/usr/share/fonts/opentype/urw-base35/P052-Roman.otf
P052I=/usr/share/fonts/opentype/urw-base35/P052-Italic.otf

# Helmet, on the right: dome (circle), visor (ellipse), neck ring, side lamp.
CX=1080; CY=190; R=110

# 1) Base: near-black vertical gradient + soft cyan radial glow.
magick -size ${W}x${H} gradient:'#16181d-#08090b' \
  \( -size ${W}x${H} radial-gradient:'#10262e-#000000' -evaluate multiply 0.9 \) \
  -compose screen -composite base.png

# 2) The helmet: blurred cyan glow, dark shell, glowing visor, gold rim + neck ring, glint.
magick base.png \
  \( -clone 0 -fill none -stroke '#5fd3ff' -strokewidth 12 \
     -draw "circle $CX,$CY $CX,$((CY-R))" -blur 0x9 \) -compose screen -composite \
  -stroke none -fill 'rgba(40,52,64,0.85)' -draw "circle $CX,$CY $CX,$((CY-R))" \
  -fill 'rgba(95,211,255,0.30)' -draw "ellipse $((CX+8)),$((CY-6)) 78,52 0,360" \
  -fill none -stroke '#8fe4ff' -strokewidth 2.2 -draw "ellipse $((CX+8)),$((CY-6)) 78,52 0,360" \
  -stroke '#e8c87e' -strokewidth 2.8 -draw "circle $CX,$CY $CX,$((CY-R))" \
  -stroke '#c9a45c' -strokewidth 3 -draw "ellipse $CX,$((CY+R-6)) 70,14 0,180" \
  -stroke none -fill '#f4dfa8' -draw "circle $((CX-R+18)),$((CY-20)) $((CX-R+18)),$((CY-13))" \
  -fill 'rgba(230,250,255,0.85)' -draw "translate $((CX+40)),$((CY-34)) rotate 35 rectangle -4,-18 4,18" \
  helmet.png

# 3) Typography (left-aligned so it clears the helmet).
magick helmet.png \
  -font "$P052" -gravity northwest \
  -fill '#9a8a5e' -pointsize 30 -kerning 14 -annotate +72+58 "m a r t h" \
  -fill '#eae1cb' -pointsize 84 -kerning 5 -annotate +68+92 "LOOT FIX" \
  -fill '#c9a45c' -pointsize 26 -kerning 21 -annotate +76+206 "S T A R F I E L D" \
  -font "$P052I" -fill '#8d939e' -pointsize 22 -kerning 1 \
  -annotate +74+270 "loot what the dead were wearing  —  suits, helmets, packs and clothes" \
  nexus-banner.png
rm -f base.png helmet.png
echo "wrote nexus-banner.png (${W}x${H})"
