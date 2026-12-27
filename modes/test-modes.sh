#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Tries every video mode of the PineCube and writes down how well it did. Run
# as root on the board: bash test-modes.sh
#
# It stops the live stream (pinecam) and swaps in an updated encoder driver
# while it runs. At the end it puts both back as they were. A restart of the
# board also undoes everything.

cd "$(dirname "$0")" || exit 1
export LC_ALL=C
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root"
	exit 1
fi
if [ "$(uname -r)" != 6.18.71-current-sunxi ]; then
	echo "The updated driver is for kernel 6.18.71-current-sunxi, and this is $(uname -r)"
	exit 1
fi
start=/usr/local/lib/pinecam/start-video-engine.sh
if [ ! -e "$start" ]; then
	echo "Please install the live stream (pinecam) first"
	exit 1
fi

finish() {
	trap - EXIT INT TERM HUP
	echo "Putting the live stream back..."
	pkill -x cam264 && sleep 1
	rmmod sunxi_cedrus 2>/dev/null
	modprobe sunxi-cedrus
	systemctl start pinecam
	sleep 5
	systemctl is-active -q pinecam && echo "The live stream is running again." ||
		echo "The live stream did not start. Restart the board to get it back."
}

waited=0
while pgrep -f armbian-apt-updates >/dev/null && [ $waited -lt 600 ]; do
	[ $waited -eq 0 ] && echo "Waiting for Armbian's update check to finish, up to 10 minutes..."
	sleep 10
	waited=$((waited + 10))
done

trap finish EXIT
trap 'exit 1' INT TERM HUP
rm -rf results results.tar.gz
mkdir results
chmod +x cam264
systemctl stop pinecam
"$start" || exit 1

state() { grep -E 'MemAvailable|SwapFree|CmaTotal|CmaFree' /proc/meminfo | tr -s ' ' | tr '\n' ';'; echo; }

mode() {
	local name=$1 status run
	shift
	echo "== $name: cam264 $*"
	sync
	echo 3 > /proc/sys/vm/drop_caches
	./cam264 "$@" "results/$name.h264" &
	run=$!
	sleep 3
	echo "during: $(state)"
	wait "$run"
	status=$?
	[ $status -eq 0 ] || echo "exit status $status"
	dmesg -c >> results/dmesg.txt
}

{
	uname -r
	uptime
	echo "before: $(state)"
	pgrep -af armbian-apt-updates
	dmesg -c > results/dmesg.txt

	rmmod sunxi_cedrus
	modprobe -a v4l2-mem2mem videobuf2-v4l2 videobuf2-dma-contig
	if ! insmod ./sunxi-cedrus.ko; then
		echo "PROBLEM: the updated driver did not load"
		dmesg | tail -5
		exit 1
	fi
	sleep 3

	mode pattern-720p  -p -n 60 -r 30 -w 1280 -h 720
	mode pattern-1080p -p -n 40 -r 30 -w 1920 -h 1080
	mode encoder-only-720p  -B -n 300 -r 30 -w 1280 -h 720
	mode encoder-only-1080p -B -n 150 -r 30 -w 1920 -h 1080

	mode camera-480p60        -n 360 -r 60 -w 640  -h 480
	mode camera-720p30        -n 180 -r 30 -w 1280 -h 720  -q 26
	mode camera-720p30-best   -n 180 -r 30 -w 1280 -h 720  -q 18
	mode camera-1080p15       -n 90  -r 15 -w 1920 -h 1080 -q 26
	mode camera-1080p15-best  -n 90  -r 15 -w 1920 -h 1080 -q 18
	mode camera-1080p30       -n 180 -r 30 -w 1920 -h 1080 -q 26
	mode camera-1080p30-small -n 180 -r 30 -w 1920 -h 1080 -q 34
	mode camera-5mp15         -n 60  -r 15 -w 2592 -h 1944 -q 28 -N 3
	echo "after: $(state)"
} 2>&1 | tee results/result.txt
dmesg >> results/dmesg.txt
tar czf results.tar.gz results
finish
echo
echo "Finished: $(pwd)/results.tar.gz"
