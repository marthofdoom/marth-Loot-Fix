#!/usr/bin/env bash
# Draws suit.png (600x600, transparent): a spacesuit bust, front view: helmet with visor, collar ring,
# shoulders, arms, chest unit, backpack edges and a status light. Used by make_banner.sh and make_logo_16x9.sh.
set -euo pipefail
cd "$(dirname "$0")"
S=600
GOLD='#e8c87e'; GOLD2='#c9a45c'; SHELL='rgba(52,64,78,0.95)'; SHELL2='rgba(70,84,100,0.95)'
CYAN='#5fd3ff'
magick -size ${S}x${S} xc:none \
  -stroke "$GOLD2" -strokewidth 5 -fill "$SHELL2" \
    -draw "roundrectangle 70,330 150,580 40,40" -draw "roundrectangle 450,330 530,580 40,40" \
  -fill 'rgba(40,50,62,0.98)' -draw "roundrectangle 96,250 504,330 40,40" \
  -fill "$SHELL" -draw "roundrectangle 118,300 482,600 70,70" \
  -fill 'rgba(30,38,48,0.98)' -stroke "$GOLD" -strokewidth 4 -draw "roundrectangle 225,385 375,500 16,16" \
  -stroke none -fill "$CYAN" -draw "rectangle 245,405 300,417" -draw "rectangle 245,427 335,439" \
  -fill '#ff9b4a' -draw "circle 350,470 350,480" -fill '#7cf29a' -draw "circle 318,470 318,480" \
  -fill 'rgba(46,56,68,0.98)' -stroke "$GOLD2" -strokewidth 8 -draw "ellipse 300,318 150,24 0,360" \
  -stroke "$GOLD" -strokewidth 6 -fill 'rgba(36,46,58,1)' -draw "circle 300,175 300,25" \
  -fill 'rgba(95,211,255,0.35)' -stroke '#8fe4ff' -strokewidth 4 -draw "roundrectangle 200,105 400,235 60,60" \
  -stroke none -fill '#f4dfa8' -draw "circle 170,130 170,142" -draw "circle 430,130 430,142" \
  -fill 'rgba(230,250,255,0.85)' -draw "translate 352,140 rotate 35 rectangle -7,-30 7,30" \
  suit.png
# Glow behind the suit.
magick suit.png \( +clone -background "$CYAN" -shadow 70x14+0+0 \) +swap -background none -layers merge +repage \
  -gravity center -extent ${S}x${S} suit.png
echo "wrote suit.png"
