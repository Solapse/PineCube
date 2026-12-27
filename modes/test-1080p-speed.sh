#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Looks for a frame rate above 15 at which the PineCube's 1080p picture is still
# clean. Run as root on the board: bash test-1080p-speed.sh
#
# Each run starts at 15 frames a second. After a second it speeds up the camera's
# clock, and in half of the runs also moves the moment at which the camera changes
# its data lines. The camera forgets both when the run ends. The live stream stops
# during the test and starts again at the end.

cd "$(dirname "$0")" || exit 1
export LC_ALL=C
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root"
	exit 1
fi
if ! grep -qs O /sys/module/sunxi_cedrus/taint; then
	echo "Please install the new version of the live stream (pinecam) first"
	exit 1
fi
cam264=/usr/local/lib/pinecam/cam264

finish() {
	trap - EXIT INT TERM HUP
	pkill -x cam264
	sleep 3
	systemctl start pinecam
	sleep 8
	systemctl is-active -q pinecam && echo "The live stream is running again." ||
		echo "The live stream did not start. Restart the board to get it back."
}
trap finish EXIT
trap 'exit 1' INT TERM HUP

rm -rf speed speed.tar.gz
mkdir speed
chmod +x camreg
modprobe i2c-dev 2>/dev/null
systemctl stop pinecam

# run name multiplier polarity: the camera makes multiplier * 30 / 84 frames a second
run() {
	local job
	echo "== $1: multiplier $2, polarity $3"
	# The camera keeps its settings until it has been off for a second
	sleep 3
	$cam264 -n 90 -r 15 -w 1920 -h 1080 -q 34 "speed/$1.h264" &
	job=$!
	sleep 2.5
	./camreg 0x3036
	./camreg 0x4740
	./camreg 0x4740 "$3"
	./camreg 0x3036 "$2"
	wait "$job" || echo "exit status $?"
	dmesg -c >> speed/dmesg.txt
}

{
	uname -r
	dmesg -c > speed/dmesg.txt
	run 15 42 0x23
	run 15-edge 42 0x03
	run 20 56 0x23
	run 20-edge 56 0x03
	run 24 67 0x23
	run 24-edge 67 0x03
	run 30 84 0x23
	run 30-edge 84 0x03
} 2>&1 | tee speed/result.txt
tar czf speed.tar.gz speed
finish
echo
echo "Finished: $(pwd)/speed.tar.gz"
