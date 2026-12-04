#!/bin/bash
# Progression de l'écriture M5 (macOS -> USERDATA) : Go, %, Mo/s, temps restant.
A=${ADB:-adb}
t=68719476736
w() { $A shell 'for p in $(pidof dd); do grep -q sda34 /proc/$p/cmdline && grep wchar /proc/$p/io; done' 2>/dev/null | awk '{print $2}' | head -1; }
p=$(w); p=${p:-0}
while true; do
  sleep 5
  s=$(w)
  if [ -z "$s" ]; then printf '\rdd terminé (ou absent) — vérification du hash en cours                      \n'; break; fi
  d=$((s - p))
  if [ $d -gt 0 ]; then r=$(( (t - s) * 5 / d )); eta=$(printf '%dh%02dm%02ds' $((r/3600)) $((r%3600/60)) $((r%60))); else eta='--'; fi
  printf '\r%6.2f / 68.72 Go  (%5.1f %%)  %6.1f Mo/s  reste %s     ' \
    "$(echo "$s/1000000000" | bc -l)" "$(echo "$s*100/$t" | bc -l)" "$(echo "$d/5000000" | bc -l)" "$eta"
  p=$s
done
