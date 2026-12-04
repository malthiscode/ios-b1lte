#!/bin/bash
# Says whether the kernel's USB port (/dev/cu.usbmodem01) is there, without ever opening it,
# so it never interferes with b2l-usb.py or usb-log.py captures. Ctrl-C to stop.
PORT=${1:-/dev/cu.usbmodem01}
last=""
while :; do
	if [ -e "$PORT" ]; then now="DÉTECTÉ"; else now="absent"; fi
	if [ "$now" != "$last" ]; then
		printf '\n%s  port %s : %s\n' "$(date +%H:%M:%S)" "$PORT" "$now"
		last=$now
	fi
	printf '\r%s  %s   ' "$(date +%H:%M:%S)" "$now"
	sleep 0.5
done
