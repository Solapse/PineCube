#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Installs talking through the PineCube's speaker, beside the live stream (pinecam).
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
	# Stopping it also puts the microphone back
	systemctl disable --now pinecam-talk
	rm -f /etc/systemd/system/pinecam-talk.service /etc/default/pinecam-talk
	rm -f /usr/local/bin/pinecam-talk
	rm -rf /usr/local/lib/pinecam-talk
	systemctl daemon-reload
	echo "Removed. The live stream was not touched."
	exit 0
fi

set -e
if ! grep -qs "^CAM264_AUTH=." /etc/default/pinecam; then
	echo "Install the live stream (pinecam) first: its password protects the speaker too."
	exit 1
fi
systemctl stop pinecam-talk 2>/dev/null || true
install -D -m 755 pinecam-talkd /usr/local/lib/pinecam-talk/pinecam-talkd
install -m 644 speech.al /usr/local/lib/pinecam-talk/
install -m 755 pinecam-talk /usr/local/bin/
install -m 644 pinecam-talk.service /etc/systemd/system/
if [ ! -e /etc/default/pinecam-talk ]; then
	cat > /etc/default/pinecam-talk <<EOF
# Settings of the PineCube's speaker. After a change: systemctl restart pinecam-talk

# 1 to 10, in steps of 3 dB
VOLUME=6
# How the speaker is wired, 0 or 1. "pinecam-talk test" finds it out.
WIRING=1
TALK_PORT=8570
# -d turns the microphone down while somebody talks, so that they don't hear
# themselves and nothing howls. Leave it empty to hear both sides at once.
TALK_OPTIONS=-d
EOF
fi
systemctl daemon-reload
systemctl enable pinecam-talk
systemctl start pinecam-talk
set +e
sleep 3
if ! systemctl is-active -q pinecam-talk; then
	echo "PROBLEM: it did not start. The log says:"
	journalctl -u pinecam-talk -b -n 20 --no-pager
	exit 1
fi
pinecam-talk status
echo "Installed. To test it: pinecam-talk test, or pinecam-talk speech"
