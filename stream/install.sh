#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Installs the PineCube live stream and starts it, now and at every boot.
# Run as root on the board: bash install.sh
# To remove it: bash install.sh remove
cd "$(dirname "$0")" || exit 1
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root: sudo bash install.sh"
	exit 1
fi
# systemd refuses to reload with less than 16 MB free in /run, and Debian gives
# /run only a tenth of the memory. This raises the limit until the next reboot;
# it does not reserve any memory.
if [ "$(df --output=avail -k /run | tail -1)" -lt 20480 ]; then
	mount -o remount,size=32M /run
fi

if [ "$1" = remove ]; then
	systemctl disable --now pinecam
	rm -f /etc/systemd/system/pinecam.service /etc/default/pinecam
	rm -f /usr/local/bin/pinecam-mode
	rm -rf /usr/local/lib/pinecam
	systemctl daemon-reload
	echo "Removed."
	exit 0
fi

set -e
systemctl stop pinecam 2>/dev/null || true
mkdir -p /usr/local/lib/pinecam
install -m 755 cam264 start-video-engine.sh camera-speed.sh speed-test/camreg /usr/local/lib/pinecam/
install -m 644 pinecube-video-engine.dtbo /usr/local/lib/pinecam/
install -m 755 pinecam-mode /usr/local/bin/
for driver in driver/*/sunxi-cedrus.ko; do
	[ -e "$driver" ] && install -D -m 644 "$driver" "/usr/local/lib/pinecam/$driver"
done
install -m 644 pinecam.service /etc/systemd/system/
if [ ! -e /etc/default/pinecam ]; then
	password=$(od -An -N6 -tx1 /dev/urandom | tr -d ' \n')
	(umask 077; cat > /etc/default/pinecam <<EOF
# Settings of the PineCube live stream. After a change: systemctl restart pinecam

# Viewers must give this name and password. Letters and digits only.
CAM264_AUTH=pine:$password
PORT=8554
# The command pinecam-mode sets the next five. The camera has these sizes:
# 1920x1080 at 15 or 20 frames a second, 1280x720 at 15 or 30, 640x480 at 15, 30 or 60
WIDTH=1920
HEIGHT=1080
FPS=15
# Frames between key frames
GOP=30
# The stream drops quality to stay below about this many kbit/s
KBPS=8000
# Picture quality: lower is better and needs more data (20 to 40)
QP=26
# -R turns the picture upside down
OPTIONS=
EOF
	)
fi
# Settings from before there was sound
if ! grep -q "^SOUND=" /etc/default/pinecam; then
	[ -z "$(tail -c 1 /etc/default/pinecam)" ] || echo >> /etc/default/pinecam
	cat >> /etc/default/pinecam <<EOF
# Volume of the microphone, 1 to 10. 0 leaves the sound out.
SOUND=8
EOF
fi
systemctl daemon-reload
# Settings of the first version have no picture size
if ! grep -q "^WIDTH=" /etc/default/pinecam; then
	pinecam-mode 1080p >/dev/null || true
fi
systemctl enable pinecam
systemctl start pinecam || true
set +e

echo "Starting..."
for _ in $(seq 20); do
	sleep 1
	journalctl -u pinecam -b --since "-30s" -o cat 2>/dev/null | grep -q "^streaming on port" && break
done
sleep 5
if ! systemctl is-active -q pinecam; then
	echo "PROBLEM: the stream did not start. The log says:"
	grep -E 'MemAvailable|Cma' /proc/meminfo
	journalctl -u pinecam -b -n 20 --no-pager
	exit 1
fi
. /etc/default/pinecam
address=$(ip -4 route get 1.1.1.1 2>/dev/null | sed -n 's/.* src \([0-9.]*\).*/\1/p')
echo
journalctl -u pinecam -b -n 15 -o cat --no-pager | grep -E '^(streaming on|note:|[0-9] buffers)' | tail -4
echo "The camera is live. Open this address in VLC (Media, Open Network Stream):"
echo
echo "  rtsp://${CAM264_AUTH:+$CAM264_AUTH@}${address:-$(hostname)}:$PORT/"
echo
echo "To change the picture size: pinecam-mode 1080p, 1080p20, 720p or 480p"
