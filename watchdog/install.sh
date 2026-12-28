#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Makes the PineCube restart by itself when it freezes, with the chip's own watchdog.
# Run as root on the board: bash install.sh
#   bash install.sh test      freezes the board on purpose, to see it come back
#   bash install.sh remove    switches it off and removes it
cd "$(dirname "$0")" || exit 1
unit=pinecam-watchdog
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root: sudo bash install.sh"
	exit 1
fi
# systemd refuses to reload with less than 16 MB free in /run. This raises the
# limit until the next reboot; it does not reserve any memory.
if [ "$(df --output=avail -k /run | tail -1)" -lt 20480 ]; then
	mount -o remount,size=32M /run
fi

case $1 in
"")
	if [ ! -c /dev/watchdog0 ]; then
		echo "PROBLEM: this system has no watchdog driver. Nothing was changed."
		exit 1
	fi
	set -e
	systemctl stop $unit 2>/dev/null || true
	install -D -m 755 pinecam-watchdogd /usr/local/lib/$unit/pinecam-watchdogd
	install -m 644 $unit.service /etc/systemd/system/
	set +e
	# A busy board can answer these too late, so look at the result instead
	systemctl daemon-reload
	systemctl enable $unit
	systemctl start $unit
	for _ in $(seq 30); do
		sleep 2
		journalctl -u $unit -b -n 1 -o cat --no-pager | grep -q "^watching" && break
	done
	if ! pidof ${unit}d >/dev/null || [ ! -e /etc/systemd/system/multi-user.target.wants/$unit.service ]; then
		echo "PROBLEM: it did not start. The log says:"
		journalctl -u $unit -b -n 10 --no-pager
		systemctl disable --now $unit
		exit 1
	fi
	journalctl -u $unit -b -o cat --no-pager | grep "^watching" | tail -1
	echo "Installed. It also starts at every boot."
	;;
test)
	if ! pidof ${unit}d >/dev/null; then
		echo "Run this first: bash install.sh"
		exit 1
	fi
	echo "Freezing the board in 3 seconds. This connection will hang or drop."
	echo "The board should start again by itself about 20 seconds later."
	# From here on it no longer needs the connection
	(
		trap '' HUP
		sleep 3
		sync
		# Make the card read-only first, so that the crash can't damage it
		echo u > /proc/sysrq-trigger
		sleep 3
		echo 0 > /proc/sys/kernel/panic
		echo c > /proc/sysrq-trigger
	) < /dev/null > /dev/null 2>&1 &
	;;
remove)
	systemctl disable --now $unit
	rm -f /etc/systemd/system/$unit.service
	rm -rf /usr/local/lib/$unit
	systemctl daemon-reload
	echo "Removed."
	;;
*)
	echo "usage: bash install.sh [test|remove]"
	exit 2
	;;
esac
