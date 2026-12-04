#!/bin/bash
# Progression du rapatriement des morceaux modifiés (350 x 16 Mio) dans shadow.img.
f=~/Developer/s10-port/macos-root-26B123/shadow.img; t=$((350*16777216)); p=0
while true; do
  s=$(stat -f %z "$f" 2>/dev/null || echo 0); d=$((s-p))
  if [ $d -gt 0 ]; then r=$(( (t-s)*5/d )); eta=$(printf '%dm%02ds' $((r/60)) $((r%60))); else eta='--'; fi
  printf '\r%5.2f / 5.87 Go  (%3d %%)  %5.1f Mo/s  reste %s     ' "$(echo "$s/1000000000"|bc -l)" $((s*100/t)) "$(echo "$d/5000000"|bc -l)" "$eta"
  [ $s -ge $t ] && { echo; echo "Rapatriement fini."; break; }
  p=$s; sleep 5
done
