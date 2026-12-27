#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Runs the camera at 20 frames a second in 1080p. Its driver only knows 15 and 30
# there, and at 30 the picture has broken lines. The camera's clock multiplier,
# register 0x3036, is 42 (0x2a) for 15 frames a second in 1080p, so 56 gives 20.
[ "$FPS" = 20 ] && [ "$HEIGHT" = 1080 ] || exit 0
camreg=$(dirname "$0")/camreg

# The driver sets the clock again while the stream starts, so make sure it stays.
# Any other value than 0x2a is another picture size, which must keep its clock.
for _ in $(seq 20); do
	sleep 1
	case $("$camreg" 0x3036 2>/dev/null) in
	*0x2a) "$camreg" 0x3036 0x38 >/dev/null 2>&1; stable=0 ;;
	*0x38) stable=$((stable + 1)); [ "$stable" -ge 3 ] && echo "camera at 20 fps" && exit 0 ;;
	esac
done
echo "note: the camera stayed at its normal speed"
exit 0
