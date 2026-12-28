#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Installs night vision for the PineCube, beside the live stream (pinecam).
# Run as root on the board: bash install.sh
# To remove it: bash install.sh remove
cd "$(dirname "$0")" || exit 1
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root: sudo bash install.sh"
	exit 1
fi
# systemd refuses to reload with less than 16 MB free in /run. This raises the
# limit until the next reboot; it does not reserve any memory.
if [ "$(df --output=avail -k /run | tail -1)" -lt 20480 ]; then
	mount -o remount,size=32M /run
fi

if [ "$1" = remove ]; then
	# Stopping it also puts the camera back to day
	systemctl disable --now pinecam-night
	rm -f /etc/systemd/system/pinecam-night.service /etc/default/pinecam-night
	rm -f /usr/local/bin/pinecam-night
	rm -rf /usr/local/lib/pinecam-night
	systemctl daemon-reload
	echo "Removed."
	exit 0
fi

set -e
systemctl stop pinecam-night 2>/dev/null || true
install -D -m 755 pinecam-nightd /usr/local/lib/pinecam-night/pinecam-nightd
install -m 755 restart-camera.sh /usr/local/lib/pinecam-night/
install -m 755 pinecam-night /usr/local/bin/
install -m 644 pinecam-night.service /etc/systemd/system/
if [ ! -e /etc/default/pinecam-night ]; then
	cat > /etc/default/pinecam-night <<EOF
# Settings of the PineCube's night vision. After a change: systemctl restart pinecam-night

# auto, day or night. The command pinecam-night sets it.
MODE=auto
# Night starts when the camera sees less light than this. "pinecam-night status"
# shows how much it sees now. A higher number switches to night sooner.
NIGHT_BELOW=55
# How the board is wired. "pinecam-night test" finds these out in a dark room.
LED_ON=0
FILTER_DAY=0
EOF
fi
# Settings of the first version have no frame rate
if ! grep -q "^NIGHT_FPS=" /etc/default/pinecam-night; then
	cat >> /etc/default/pinecam-night <<EOF
# Frames a second at night. Fewer give a brighter picture, but blur what moves
NIGHT_FPS=5
EOF
fi
systemctl daemon-reload
# A camera that hung keeps the stream from starting
if [ -e /etc/systemd/system/pinecam.service ] && ! systemctl is-active -q pinecam; then
	echo "The stream isn't running, restarting the camera..."
	/usr/local/lib/pinecam-night/restart-camera.sh || echo "It did not start. Restart the board, then check: pinecam-night status"
fi
systemctl enable pinecam-night
systemctl start pinecam-night
set +e
sleep 3
if ! systemctl is-active -q pinecam-night; then
	echo "PROBLEM: night vision did not start. The log says:"
	journalctl -u pinecam-night -b -n 20 --no-pager
	exit 1
fi
echo "Night vision is installed."
pinecam-night status
echo
echo "If it stays black in the dark, make the room dark and run: pinecam-night test"
