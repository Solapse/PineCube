#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Checks the PineCube's H.264 hardware decoder. Run as root on the board:
#   bash test-decoder.sh
#
# Each clip is decoded by the video engine, and the MD5 of every decoded pixel is
# compared with the MD5 that ffmpeg's software decoder gave on a PC. H.264
# decoding is exact, so a correct decoder must match to the last bit.
#
# Needs the live stream (pinecam) to be installed, because its start script turns
# the video engine on. The player in player/ runs from this folder, so nothing is
# installed. The live stream stops during the test and starts again at the end.

cd "$(dirname "$0")" || exit 1
export LC_ALL=C
if [ "$(id -u)" -ne 0 ]; then
	echo "Please run this as root"
	exit 1
fi
here=$PWD
lib=/usr/local/lib/pinecam
ve=/sys/bus/platform/devices/1c0e000.video-codec
out=$here/results

was_running=
systemctl is-active -q pinecam && was_running=1
finish() {
	trap - EXIT INT TERM HUP
	pkill -f "$here/player/gst-" 2>/dev/null
	rm -f "$here/registry.bin" "$here/speed.h264"
	[ -n "$was_running" ] || return
	systemctl start pinecam
	sleep 8
	if systemctl is-active -q pinecam; then
		echo "The live stream is running again."
	else
		echo "The live stream did not start. Restart the board to get it back."
	fi
}
trap finish EXIT
trap 'exit 1' INT TERM HUP

gst() {
	local tool=$1; shift
	GST_PLUGIN_SYSTEM_PATH='' GST_PLUGIN_PATH="$here/player/plugins" \
	GST_REGISTRY="$here/registry.bin" GST_REGISTRY_FORK=no \
		timeout -k 5 60 "$here/player/lib/ld-linux-armhf.so.3" \
		--library-path "$here/player/lib" "$here/player/gst-$tool-1.0" "$@"
}
irqs() { awk '/1c0e000/ { n = 0; for (i = 2; i <= NF && $i ~ /^[0-9]+$/; i++) n += $i; print n }' /proc/interrupts; }
ms() { echo $(( $(date +%s%N) / 1000000 )); }
free_memory() { sync; echo 3 > /proc/sys/vm/drop_caches; echo 1 > /proc/sys/vm/compact_memory; }

# speed clip times: milliseconds to decode the clip that many times in a row
speed() {
	local start
	for _ in $(seq "$2"); do cat "clips/$1"; done > "$here/speed.h264"
	free_memory
	start=$(ms)
	gst launch filesrc location="$here/speed.h264" ! h264parse ! v4l2slh264dec ! \
		fakevideosink sync=false > "$out/${1%.h264}.speed$2" 2>&1 && echo $(( $(ms) - start ))
}

test_all() {
	echo "== System"
	uname -r
	tr '\0' '\n' < /proc/device-tree/model; echo
	uptime
	systemctl stop pinecam 2>/dev/null
	sleep 2

	echo "== Video engine"
	if [ ! -e "$ve/driver" ]; then
		[ -x $lib/start-video-engine.sh ] || { echo "STOP: please install the live stream (pinecam) first"; return 1; }
		$lib/start-video-engine.sh
	fi
	[ -e "$ve/driver" ] || { echo "STOP: the video engine driver did not start"; return 1; }
	echo "driver: running, taint '$(cat /sys/module/sunxi_cedrus/taint 2>/dev/null)'"
	grep -H . /sys/class/video4linux/video*/name
	free_memory
	grep -E 'MemTotal|MemAvailable|CmaTotal|CmaFree' /proc/meminfo
	if ! gst inspect v4l2slh264dec > "$out/decoder.txt" 2>&1; then
		echo "STOP: the player can't use the decoder"
		tail -5 "$out/decoder.txt"
		return 1
	fi
	echo "decoder: found"

	local want file before got pass=0 fail=0 result log try short long
	while read -r want file; do
		log=$out/${file%.h264}.log
		before=$(irqs)
		# Video memory can be in pieces for a moment, so try up to three times
		for try in 1 2 3; do
			free_memory
			gst launch -m filesrc location="clips/$file" ! h264parse ! \
				v4l2slh264dec ! videocodectestsink > "$log" 2>&1
			grep -q 'Not enough memory' "$log" || break
			grep -E 'CmaFree' /proc/meminfo
			sleep 5
		done
		before=$(( $(irqs) - before ))
		got=$(sed -n 's/.*checksum=(string)\([0-9a-f]\{32\}\).*/\1/p' "$log" | head -1)
		if [ "$got" = "$want" ]; then
			result=PASS; pass=$((pass + 1))
		else
			result=FAIL; fail=$((fail + 1))
		fi
		echo "$result $file: $before decoder interrupts, attempt $try"
		if [ "$result" = PASS ]; then
			# The decoder's own speed: 60 frames and 600 frames without
			# looking at the pixels. The difference leaves out the start-up.
			short=$(speed "$file" 1)
			long=$(speed "$file" 10)
			if [ -n "$short" ] && [ -n "$long" ] && [ "$long" -gt "$short" ]; then
				echo "     540 frames in $((long - short)) ms: $((540000 / (long - short))) frames a second"
			else
				echo "     speed not measured"
			fi
		fi
		if [ "$result" = FAIL ]; then
			echo "     expected $want, got ${got:-no output}"
			grep -iE 'error|warn|not-negotiated|memory' "$log" | head -5 | sed 's/^/     /'
			# What went wrong: a checksum of every frame, and the first pictures
			gst launch filesrc location="clips/$file" ! h264parse ! \
				v4l2slh264dec ! checksumsink hash=md5 > "$log.frames" 2>&1
			gst launch filesrc location="clips/$file" ! h264parse ! \
				v4l2slh264dec ! identity eos-after=4 ! \
				filesink location="$here/speed.h264" > /dev/null 2>&1
			head -c 13000000 "$here/speed.h264" | gzip -1 > "$log.nv12.gz"
		fi
	done < clips/expected.md5

	echo "== Kernel messages"
	dmesg | grep -iE 'cedrus|1c0e000|cma|oom|out of memory' | tail -20
	echo "== Result: $pass passed, $fail failed"
}

rm -rf "$out" results.tar.gz
mkdir "$out"
test_all 2>&1 | tee "$out/result.txt"
tar czf results.tar.gz results
finish
if ! grep -q '^== Result: .* 0 failed' "$out/result.txt"; then
	echo "Something failed. The details are in $here/results.tar.gz"
fi
