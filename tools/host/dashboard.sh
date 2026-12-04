#!/bin/zsh
# dashboard.sh -- B1L-0424 : tableau de bord rafraîchi toutes les 5 s, ouvert à chaque synchro ou build.
#  - téléphone : TWRP (adb recovery), Android (adb device), ou console USB (/dev/cu.usbmodem01) avec macOS ou iOS
#  - empreintes téléphone (/tmp/q.* sur le téléphone, 4096 blocs de 16 Mo), empreintes Mac (la.0..la.3)
#  - rapatriement / envoi : macos-root-26B123/sync-step.txt, lignes "étiquette|fichier.idx|fichier.log"
#    (fait = lignes du .log, total = lignes du .idx)
#  - builds en cours (noyau, Metal, flash) et dernière ligne du dernier journal de chacun
A=${ADB:-adb}
R=~/Developer/s10-port
I=$R/macos-root-26B123
os_cache=""; os_at=0
bar() { # bar fait total
  local d=${1:-0} t=${2:-0} w=30 f=0
  (( t > 0 )) && f=$(( d * w / t ))
  (( f > w )) && f=$w
  printf '[%s%s] %5s/%-5s' "${(l:$f::#:)}" "${(l:$((w-f))::.:)}" "$d" "$t"
}
while true; do
  out=$'\e[H\e[2J'"Tableau de bord S10 — $(date +%H:%M:%S)"$'\n\n'
  st=$($A get-state 2>/dev/null)
  if [[ $st == recovery ]]; then tel="TWRP (adb recovery)"
  elif [[ $st == device ]]; then tel="Android (adb)"
  elif [[ -e /dev/cu.usbmodem01 ]]; then
    # shortcut: le port n'est lu que s'il est libre, et au plus toutes les 30 s (une capture en cours garde la main)
    if (( SECONDS - os_at > 30 )) && ! lsof /dev/cu.usbmodem01 >/dev/null 2>&1; then
      p=$(cd $R && python3 -I b1l-tools/b2l-usb.py ps 2>/dev/null)
      if [[ $p == *WindowServer* ]]; then os_cache="macOS"
      elif [[ $p == *SpringBoard* || $p == *backboardd* ]]; then os_cache="iOS"
      else os_cache="système inconnu"; fi
      os_at=$SECONDS
    fi
    tel="console USB : ${os_cache:-…}"
  else tel="non vu (ni adb ni USB)"; fi
  out+="Téléphone : $tel"$'\n\n'
  if [[ $st == recovery ]]; then
    q=$($A shell 'cat /tmp/q.* 2>/dev/null' 2>/dev/null | tr -d '\r')
    if [[ -n $q ]]; then
      n=$(print -r -- "$q" | grep -vc done); d=$(print -r -- "$q" | grep -c done)
      out+="Empreintes tél.  $(bar $n 4096)  ($d/8 finis)"$'\n'
    fi
  fi
  l=$(cat $I/la.0 $I/la.1 $I/la.3 $I/la.2 2>/dev/null | wc -l | tr -d ' ')
  out+="Empreintes Mac   $(bar $l 4096)"$'\n'
  if [[ -f $I/sync-step.txt ]]; then
    while IFS='|' read -r lab idx log; do
      [[ -z $lab ]] && continue
      t=$(wc -l < $I/$idx 2>/dev/null | tr -d ' '); e=$(wc -l < $I/$log 2>/dev/null | tr -d ' ')
      out+="$(printf '%-16s' $lab) $(bar ${e:-0} ${t:-0})"$'\n'
    done < $I/sync-step.txt
  fi
  out+=$'\n=== Dernier build b1l-build.sh ===\n'"$(bash $R/b1l-tools/watch-build.sh --once 2>/dev/null)"$'\n'
  out+=$'\nAutres builds en cours :\n'
  b=$(pgrep -fl 'build-kernel.sh|b1l-build.sh|build-metal-macos.sh|ninja -C' 2>/dev/null | grep -v pgrep | cut -c1-110)
  out+="${b:-  aucun}"$'\n'
  for g in "$R/beyond2lte-ios/out/build-macos-*.log" "$R/beyond2lte-ios/out/build-metal-macos-*.log" "$R/flash-*.log"; do
    f=$(ls -t ${~g} 2>/dev/null | head -1)
    [[ -n $f ]] && out+="  ${f:t} ($(date -r $f +%H:%M)) : $(tail -1 $f | tr -d '\r' | cut -c1-80)"$'\n'
  done
  print -n -- "$out"
  sleep 5
done
