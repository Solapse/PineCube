#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Makes an Armbian image for the PineCube that boots and brings up Ethernet.
#
#   ./fix-image.sh Armbian_..._Pinecube_..._minimal.img.xz fixed.img
#
# Needs: apt install device-tree-compiler e2fsprogs xz-utils
# It works on a copy, and doesn't need root.
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
if [ $# -ne 2 ] || [ ! -f "$1" ] || [ -e "$2" ]; then
	echo "usage: $0 image.img[.xz] new.img   (new.img must not exist yet)" >&2
	exit 2
fi
new=$2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

case $1 in
*.xz) xz -dc "$1" > "$new" ;;
*) cp "$1" "$new" ;;
esac
# Where the first partition starts, from the MBR
start=$(od -An -j454 -N4 -tu4 "$new" | tr -d ' ')
fs="$new?offset=$((start * 512))"

# debugfs doesn't fail when a command does, so every write is checked below.
put() {
	debugfs -w -R "rm $2" "$fs" 2>/dev/null >&2 || true
	debugfs -w -R "write $1 $2" "$fs" >/dev/null 2>&1
	for field in "mode 0100644" "uid 0" "gid 0"; do
		debugfs -w -R "sif $2 $field" "$fs" >/dev/null 2>&1
	done
	debugfs -R "cat $2" "$fs" 2>/dev/null | cmp - "$1"
}

debugfs -R "cat /boot/armbianEnv.txt" "$fs" 2>/dev/null > "$tmp/env"
grep -q ^rootdev= "$tmp/env" || { echo "This is not an Armbian image" >&2; exit 1; }
if grep -q -E '^(kernel_addr_r|user_overlays)=' "$tmp/env"; then
	echo "This image already has its own addresses or overlays" >&2
	exit 1
fi
# Replace the address that is too low for the kernel (see docs/findings.md).
sed -i '/^fdt_addr_r=/d' "$tmp/env"
[ -z "$(tail -c1 "$tmp/env")" ] || echo >> "$tmp/env"
cat >> "$tmp/env" <<EOF
kernel_addr_r=0x42000000
fdt_addr_r=0x42C00000
ramdisk_addr_r=0x42D00000
fdt_high=0xffffffff
initrd_high=0xffffffff
user_overlays=pinecube-ethernet
EOF

# A random address, marked as locally administered and for one device
mac=$(od -An -N6 -tx1 /dev/urandom | awk '{ printf "%s2 %s %s %s %s %s", substr($1, 1, 1), $2, $3, $4, $5, $6 }')
sed "s/02 00 00 00 00 01/$mac/" "$here/pinecube-ethernet.dts" > "$tmp/eth.dts"
dtc -@ -I dts -O dtb -o "$tmp/eth.dtbo" "$tmp/eth.dts"

debugfs -w -R "mkdir /boot/overlay-user" "$fs" >/dev/null 2>&1 || true
put "$tmp/env" /boot/armbianEnv.txt
put "$tmp/eth.dtbo" /boot/overlay-user/pinecube-ethernet.dtbo
e2fsck -fn "$fs" >/dev/null || { echo "The file system check failed" >&2; exit 1; }
echo "Wrote $new. Ethernet address: ${mac// /:}"
