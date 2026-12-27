# Draft report for Armbian

**Not sent.** For the [Armbian community repository](https://github.com/armbian/community/issues) or forum.

---

**Title:** PineCube image 26.11.0-trunk.181 (trixie, 6.18.71) doesn't boot, and has no Ethernet

**Image:** `Armbian_community_26.11.0-trunk.181_Pinecube_trixie_current_6.18.71_minimal.img.xz`

### 1. U-Boot refuses to start the kernel

```
ERROR: FDT image overlaps OS image (OS=41000000..41a30ea8)
```

The kernel has grown past 9 MB, and `/boot/armbianEnv.txt` sets `fdt_addr_r=0x41900000`, which is now inside
it. With these lines instead, the board boots:

```
kernel_addr_r=0x42000000
fdt_addr_r=0x42C00000
ramdisk_addr_r=0x42D00000
fdt_high=0xffffffff
initrd_high=0xffffffff
```

### 2. Ethernet never appears

The PineCube's device tree has no MAC address, so the Ethernet driver waits for the chip ID to make one. There is no
SID node for the V3s, so the driver is deferred forever. Adding a `local-mac-address` to `&emac` with an overlay brings the port up. A SID node
for the V3s, or a random address when there is none, would solve it for everyone.

### 3. `systemctl daemon-reload` always fails

With 128 MB of memory, `/run` is smaller than the 16 MB that systemd 257 wants to keep free there:

```
Reload daemon failed: Refusing to reload, not enough space available on /run/systemd/.
Currently, 9.8M are free, but a safety buffer of 16M is enforced.
```

`mount -o remount,size=32M /run` avoids it.

### 4. The H.264 encoder could work out of the box

Armbian's cedrus encoder patches work on this board: 1280x720 at 30 fps from the camera with 5 to 12% CPU, on 6.18.71.
Only the V3s device tree nodes are missing: SRAM C1, the video engine, and the MBUS controller with its
`dma-ranges`. I can send these as a patch.

The reference buffer fix that the 7.3 series has (`h264-enc-keep-reference-buffers-in-context`) is missing from
6.18. Without it the picture smears when a program uses one input buffer twice in a row.
