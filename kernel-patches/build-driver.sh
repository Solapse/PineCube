#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Builds the updated video engine driver, which 1080p needs, for the Armbian
# kernel on your PineCube. Copy the kernel's configuration from the board first:
#
#   scp root@<address>:/boot/config-6.18.71-current-sunxi .
#   ./build-driver.sh config-6.18.71-current-sunxi
#
# Needs about 3 GB of disk space and:
#   apt install build-essential bc bison flex libssl-dev libelf-dev git curl gcc-arm-linux-gnueabihf
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
config=$(realpath "$1" 2>/dev/null) || { sed -n '3,10p' "$0"; exit 2; }
release=${config##*/config-}		# 6.18.71-current-sunxi
version=${release%%-*}			# 6.18.71
series=${version%.*}			# 6.18
case $release in
6.18.*-*-sunxi) ;;
*) echo "The driver patch is for Armbian's 6.18 kernels, not for $release" >&2; exit 1 ;;
esac

work=${WORK:-$PWD/driver-build}
mkdir -p "$work"
cd "$work"
[ -d armbian ] || git clone -q --depth 1 https://github.com/armbian/build armbian
patches=$work/armbian/patch/kernel/archive/sunxi-$series
if [ ! -d "linux-$version" ]; then
	echo "Getting Linux $version and applying Armbian's patches..."
	curl -fsSL "https://codeload.github.com/gregkh/linux/tar.gz/refs/tags/v$version" | tar xz
	cd "linux-$version"
	grep -v '^[[:space:]]*\(#\|-\|$\)' "$patches/series.conf" | while read -r p; do
		patch -p1 -s -N -f --no-backup-if-mismatch -r - < "$patches/$p" > ../patch.log ||
			echo "note: $p did not apply cleanly"
	done
	patch -p1 -s < "$here/armbian-6.18-cedrus-enc-1080p-and-reference-buffers.patch"
	cd ..
fi

cd "linux-$version"
export ARCH=arm CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
build() { make -s -j"$(nproc)" LOCALVERSION="-${release#*-}" "$@"; }
cp "$config" .config
scripts/config --set-str LOCALVERSION "" -d LOCALVERSION_AUTO
build olddefconfig
build modules_prepare
# Nothing else is built, so the linker can't check the kernel's own symbols.
build KBUILD_MODPOST_WARN=1 M=drivers/staging/media/sunxi/cedrus modules 2>&1 | grep -v undefined || true

out=$here/../stream/driver/$release
mkdir -p "$out"
"${CROSS_COMPILE}strip" --strip-debug -o "$out/sunxi-cedrus.ko" drivers/staging/media/sunxi/cedrus/sunxi-cedrus.ko
echo "Built $(realpath "$out/sunxi-cedrus.ko")"
echo "Now run make -C stream, and install the package again."
