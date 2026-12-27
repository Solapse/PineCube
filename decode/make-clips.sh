#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Makes the clips for test-decoder.sh, and the MD5 of every correct pixel, with
# ffmpeg's software encoder and decoder. Needs ffmpeg with libx264.
#
# The colours are weaker than a normal test pattern on purpose: see "Limits of the
# decoder" in ../docs/findings.md.
set -eo pipefail
cd "$(dirname "$0")"
rm -rf clips
mkdir clips

# clip name size, then the encoder's options
clip() {
	local name=$1 size=$2
	shift 2
	ffmpeg -v error -f lavfi -i "testsrc2=size=$size:rate=30:duration=2" \
		-vf "hue=s=0.7,noise=alls=5:allf=t:all_seed=7" -pix_fmt yuv420p -c:v libx264 "$@" "clips/$name.h264"
	echo "$(ffmpeg -v error -i "clips/$name.h264" -f rawvideo -pix_fmt yuv420p - | md5sum | cut -d' ' -f1) $name.h264" \
		>> clips/expected.md5
}
clip 1-intra-720p 1280x720 -profile:v main -crf 28 -g 1 -x264-params 8x8dct=0:bframes=0:ref=1:weightp=0
clip 2-baseline-p-720p 1280x720 -profile:v baseline -crf 24 -x264-params ref=1
clip 3-main-cabac-b-720p 1280x720 -profile:v main -crf 26 -x264-params ref=3:bframes=2
clip 4-high-8x8dct-720p 1280x720 -profile:v high -crf 26 -x264-params ref=4:bframes=3
clip 5-interlaced-720p 1280x720 -profile:v high -crf 26 -flags +ildct+ilme -x264-params ref=3:bframes=3:bff=1
clip 6-high-1080p 1920x1080 -profile:v high -crf 26 -x264-params ref=3:bframes=2
clip 7-high-1080p-small-memory 1920x1080 -profile:v high -crf 23 -x264-params ref=1:bframes=0:keyint=30
cat clips/expected.md5
