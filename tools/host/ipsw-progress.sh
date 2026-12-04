#!/bin/bash
# Progression du téléchargement de l'IPSW macOS : Go, %, Mo/s, temps restant.
f=${1:?usage: ipsw-progress.sh IPSW_FILE (the macOS 26B123 restore image being downloaded)}
t=25595669503
p=$(stat -f %z "$f")
while true; do
  sleep 5
  s=$(stat -f %z "$f")
  d=$((s - p))
  if [ $d -gt 0 ]; then
    r=$(( (t - s) * 5 / d ))
    eta=$(printf '%dh%02dm%02ds' $((r/3600)) $((r%3600/60)) $((r%60)))
  else
    eta='--'
  fi
  printf '\r%6.2f / 25.60 Go  (%5.1f %%)  %6.1f Mo/s  reste %s     ' \
    "$(echo "$s/1000000000" | bc -l)" "$(echo "$s*100/$t" | bc -l)" "$(echo "$d/5000000" | bc -l)" "$eta"
  p=$s
done
