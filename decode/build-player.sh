#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Builds player/: GStreamer for the PineCube in one folder, so that nothing has to be
# installed on the board. The programs and libraries are Ubuntu 24.04's for ARM. Only
# the decoder plugin is built here, with a patch that makes it use less video memory.
#
# Needs: apt install gcc-arm-linux-gnueabihf curl dpkg patch
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=${WORK:-$here/player-build}
mirror=http://ports.ubuntu.com/ubuntu-ports
version=1.24.2
packages="gstreamer1.0-plugins-bad gstreamer1.0-tools libgstreamer1.0-0 libgstreamer-plugins-base1.0-0
	libgstreamer-plugins-bad1.0-0 libglib2.0-0t64 libc6 libgudev-1.0-0 libudev1 liborc-0.4-0t64 libunwind8
	libdw1t64 libelf1t64 libpcre2-8-0 libffi8 zlib1g libmount1 libblkid1 libselinux1 libgcc-s1 libcap2
	libzstd1 liblzma5 libbz2-1.0 libdrm2"
headers="libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libgstreamer-plugins-bad1.0-dev libglib2.0-dev
	libgudev-1.0-dev"

mkdir -p "$work/deb" "$work/root"
cd "$work"
echo "Getting the packages..."
for suite in noble noble-updates; do
	for part in main universe; do
		curl -fsS "$mirror/dists/$suite/$part/binary-armhf/Packages.gz" | gunzip
		echo
	done
done > Packages
for package in $packages $headers; do
	# The last entry is the newest
	read -r file sum < <(awk -v p="$package" '
		$1 == "Package:" { mine = $2 == p }
		mine && $1 == "Filename:" { file = $2 }
		mine && $1 == "SHA256:" { sum = $2 }
		END { print file, sum }' Packages)
	deb=deb/${file##*/}
	[ -e "$deb" ] || curl -fsS -o "$deb" "$mirror/$file"
	echo "$sum  $deb" | sha256sum -c --quiet
	dpkg-deb -x "$deb" root
done

usr=$work/root/usr
lib=$usr/lib/arm-linux-gnueabihf
player=$here/player
rm -rf "$player"
mkdir -p "$player/lib" "$player/plugins" "$player/licenses"
cp "$usr/bin/gst-launch-1.0" "$usr/bin/gst-inspect-1.0" "$player/"
cp "$lib"/gstreamer-1.0/libgst{v4l2codecs,videoparsersbad,debugutilsbad,coreelements}.so "$player/plugins/"
cp -L "$lib/ld-linux-armhf.so.3" "$player/lib/"
for package in $packages; do
	cp -L "$usr/share/doc/$package/copyright" "$player/licenses/$package.txt" 2>/dev/null || true
done
# Every library that these need, and that those need
todo=$(ls "$player"/gst-* "$player"/plugins/*)
while [ -n "$todo" ]; do
	new=
	for name in $(arm-linux-gnueabihf-readelf -d $todo | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u); do
		[ -e "$player/lib/$name" ] && continue
		cp -L "$lib/$name" "$player/lib/$name"
		new="$new $player/lib/$name"
	done
	todo=$new
done

echo "Building the decoder plugin..."
rm -rf "gstreamer-$version"
curl -fsSL "https://codeload.github.com/GStreamer/gstreamer/tar.gz/refs/tags/$version" |
	tar xz --wildcards '*/gst-plugins-bad/sys/v4l2codecs/*' '*/gst-plugins-bad/gst-libs/gst/codecs/*.h'
bad=$work/gstreamer-$version/subprojects/gst-plugins-bad
patch -s -d "$bad/.." -p1 < "$here/gstreamer-$version-small-memory.patch"
cp "$here/gstreamer-$version-small-memory.patch" "$player/"
cd "$bad/sys/v4l2codecs"
cat > config.h <<EOF
#define PACKAGE "gst-plugins-bad"
#define VERSION "$version"
#define PACKAGE_VERSION "$version"
#define GST_LICENSE "LGPL"
#define GST_PACKAGE_NAME "GStreamer Bad Plugins (PineCube build)"
#define GST_PACKAGE_ORIGIN "https://github.com/Solapse/PineCube"
#define GETTEXT_PACKAGE "gst-plugins-bad-1.0"
#define HAVE_MAKEDEV_IN_SYSMACROS 1
EOF
arm-linux-gnueabihf-gcc -O2 -fPIC -shared -DHAVE_CONFIG_H -D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64 \
	-I. -I"$bad/gst-libs" -I"$usr/include/gstreamer-1.0" -I"$usr/include/glib-2.0" \
	-I"$lib/glib-2.0/include" -I"$lib/gstreamer-1.0/include" -I"$usr/include/gudev-1.0" -I"$usr/include" \
	*.c -o "$player/plugins/libgstv4l2codecs.so" \
	-Wl,-soname,libgstv4l2codecs.so -Wl,--no-undefined -Wl,-rpath-link,"$player/lib" \
	"$player"/lib/libgst{codecs,codecparsers,allocators,video,base,pbutils,reamer}-1.0.so.0 \
	"$player"/lib/lib{gudev-1.0,gobject-2.0,glib-2.0}.so.0
arm-linux-gnueabihf-strip --strip-unneeded "$player/plugins/libgstv4l2codecs.so"
echo "Built $player"
