#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Gets the PineCube's camera going again after its I2C bus hung. Stopping the stream
# cuts the camera's power, which frees the bus. Its driver then still believes that it
# streams, so load that again too.
systemctl stop pinecam
sleep 3
for module in sun6i_csi ov5640; do
	if [ -d "/sys/module/$module" ] && ! timeout 20 modprobe -r "$module"; then
		echo "$module can't be unloaded"
		systemctl start --no-block pinecam
		exit 1
	fi
done
# This loads them again
systemctl start pinecam || exit 1
sleep 3
systemctl is-active -q pinecam
