#!/bin/bash
# Progression de la comparaison tranche macOS (téléphone) / image locale : 4096 blocs de 16 Mio chacun.
A=${ADB:-adb}
L=~/Developer/s10-port/macos-root-26B123/local.sha
while true; do
  p=$($A shell 'cat /tmp/p.* | wc -l' 2>/dev/null | tr -d '\r '); p=${p:-0}
  l=$(wc -l < "$L" 2>/dev/null | tr -d ' '); l=${l:-0}
  printf '\rTéléphone : %4s / 4096 (%3d %%)   Mac : %4s / 4096 (%3d %%)   ' "$p" $((p*100/4096)) "$l" $((l*100/4096))
  [ "$p" -ge 4096 ] && [ "$l" -ge 4096 ] && { echo; echo "Comparaison prête."; break; }
  sleep 5
done
