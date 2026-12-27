#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Turns on the PineCube's video engine and loads the camera drivers. The kernel's
# own device tree leaves the video engine out, so this adds it after every boot.
ve=/sys/bus/platform/devices/1c0e000.video-codec
driver=$(dirname "$0")/driver/$(uname -r)/sunxi-cedrus.ko
overlay=/sys/kernel/config/device-tree/overlays/pinecube-video-engine

# The updated driver, needed for 1080p, if there is one for this kernel. Only a
# driver from outside the kernel has an O in its taint.
if [ -e "$driver" ] && ! grep -qs O /sys/module/sunxi_cedrus/taint; then
	[ -d /sys/module/sunxi_cedrus ] && rmmod sunxi_cedrus
	modprobe -a v4l2-mem2mem videobuf2-v4l2 videobuf2-dma-contig
	insmod "$driver" || echo "The updated driver did not load, using the kernel's own"
fi

if [ ! -d /proc/device-tree/soc/video-codec@1c0e000 ]; then
	modprobe configfs 2>/dev/null
	mountpoint -q /sys/kernel/config || mount -t configfs configfs /sys/kernel/config
	mkdir -p "$overlay" || exit 1
	cat "$(dirname "$0")/pinecube-video-engine.dtbo" > "$overlay/dtbo" || exit 1
fi
# Large pictures need big blocks of memory. File caches can be in the way.
sync
echo 3 > /proc/sys/vm/drop_caches
echo 1 > /proc/sys/vm/compact_memory
[ -d /sys/module/sunxi_cedrus ] || modprobe sunxi-cedrus || exit 1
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
