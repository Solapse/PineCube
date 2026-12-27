#!/bin/sh
# Turns on the PineCube's video engine and loads the camera drivers. The kernel's
# own device tree leaves the video engine out, so this adds it after every boot.
ve=/sys/bus/platform/devices/1c0e000.video-codec
overlay=/sys/kernel/config/device-tree/overlays/pinecube-video-engine

if [ ! -d /proc/device-tree/soc/video-codec@1c0e000 ]; then
	modprobe configfs 2>/dev/null
	mountpoint -q /sys/kernel/config || mount -t configfs configfs /sys/kernel/config
	mkdir -p "$overlay" || exit 1
	cat "$(dirname "$0")/pinecube-video-engine.dtbo" > "$overlay/dtbo" || exit 1
fi
modprobe sunxi-cedrus || exit 1
modprobe ov5640
modprobe sun6i-csi

camera() { grep -qs ov5640 /sys/class/video4linux/v4l-subdev*/name; }

for _ in $(seq 20); do
	if [ -e "$ve/driver" ] && camera; then
		udevadm settle -t 10
		exit 0
	fi
	sleep 1
done
[ -e "$ve/driver" ] || echo "The video engine driver did not start"
camera || echo "The camera did not appear"
exit 1
