# Findings

What kept the PineCube's video engine from working, and the evidence. "Board" means a real PineCube,
"emulator" means QEMU's `orangepi-pc` machine with the PineCube's device tree.

## 1. The video engine is missing from the device tree

The `cedrus` driver has had a V3s variant for years, but no V3s device tree node was merged. Martin Cerveny
posted them in November 2020; the driver patches went in, the device tree patches didn't. Without the node
the driver never starts.

`stream/src/pinecube-video-engine.dts` adds it as an overlay. `kernel-patches/0001` to `0003` do the same
for mainline Linux.

**Checked on the board:** the driver registers `cedrus` and `cedrus-enc`, and encodes.

## 2. The video engine sees memory at another address

The CPU sees DRAM at 0x40000000, the video engine at 0. For most Allwinner chips a table in `sunxi_mbus.c`
handles this. The V3s video engine isn't in it, so the device tree has to describe the MBUS controller with
`dma-ranges`, and the video engine has to point to it.

**Checked in the emulator:** without the MBUS node, CPU address 0x40000000 becomes DMA address 0x40000000,
which is wrong. With it, it becomes 0.

When the overlay is loaded at runtime, the video engine node must come *before* the MBUS node. In the other
order the kernel waits for an MBUS driver that doesn't exist, and cedrus never starts.

## 3. The published Armbian image doesn't boot

Image: `Armbian_community_26.11.0-trunk.181_Pinecube_trixie_current_6.18.71_minimal.img.xz`

```
ERROR: FDT image overlaps OS image (OS=41000000..41a30ea8)
```

The kernel is loaded at 0x41000000 and has grown past 9 MB. It now ends at 0x41a30ea8, but
`/boot/armbianEnv.txt` puts the device tree at 0x41900000. `boot-fix/fix-image.sh` moves the kernel, device
tree and ramdisk further apart.

**Checked:** the error appears with the image's own U-Boot in the emulator. The fixed image boots on the board.

## 4. The Ethernet port never appears

The PineCube's device tree has no MAC address for Ethernet. The driver then asks for the chip ID to make one,
but the V3s device tree has no node for that either, so it waits forever.

**Checked:** with a MAC address added by an overlay, Ethernet works on the board.

## 5. The encoder spoils its own reference picture

On Armbian 6.18 the encoder keeps each reference picture with the input buffer. A program that uses the same
input buffer twice in a row makes the encoder overwrite the picture it is reading. The result decodes without
errors, but smears between key frames.

Our first test pattern showed this kind of damage: 44 dB on key frames and 10 to 12 dB after them. The
program did reuse one buffer each time. The camera stream uses its buffers in turn and stayed clean.

**Checked on the board:** with changing buffers and the patched driver, the same pattern measures 46.5 dB on
average and never below 44 dB, at 720p and at 1080p.

Armbian's 7.3 kernel has a fix by Stefan Dej, who saw the same thing with FFmpeg. `cam264` avoids the fault by
always changing buffers, and the patch in `kernel-patches/` keeps the references apart.

## 6. 1080p can't go straight from the camera to the encoder

The camera interface puts the colour data right after line 1080. The 6.18 encoder driver only takes heights
that are a multiple of 16, so it looks for the colour data after line 1088. Copying each picture would solve
that but costs CPU time.

The patch in `kernel-patches/` lets the driver take 1080 lines and encode the first 1072, the largest multiple
of 16 that fits. Rounding up to 1088 would make the encoder read past the end of the picture.

**Checked on the board:** 1080p from the camera at 15 fps is clean, with colours in the right place.

## 7. systemd refuses to reload

```
Reload daemon failed: Refusing to reload, not enough space available on /run/systemd/.
Currently, 9.8M are free, but a safety buffer of 16M is enforced.
```

`/run` is limited to a tenth of the memory, which on this board is less than systemd's safety margin. So
`systemctl daemon-reload` always fails, and so does installing any package that needs it. The installer raises
the limit with `mount -o remount,size=32M /run`, until the next reboot.

## 8. 1080p at 30 fps has coloured lines

Every frame from the camera has thousands of short wrong lines, mostly green, and mostly in dark areas. The
encoder isn't the cause: it handles 1080p test pictures at 57 fps, and the same camera picture is clean at 15 fps.

The camera sends its data over 8 parallel lines. The driver's settings give these clocks:

| Mode | Clock | Wrong lines in a frame |
|---|---|---|
| 1280x720 at 30 fps | 84 MHz | none |
| 1920x1080 at 15 fps | 84 MHz | none |
| 640x480 at 60 fps | about 120 MHz (estimate) | 0.2 |
| 1920x1080 at 30 fps | 168 MHz | more than 6000 |

So the likely cause is that 168 MHz is too fast for this board to read reliably.

`modes/test-1080p-speed.sh` tested that by changing only the camera's clock:

| 1080p at | Clock | Normal clock edge | Other clock edge |
|---|---|---|---|
| 15 fps | 84 MHz | clean | coloured specks |
| 20 fps | 112 MHz | clean | coloured specks |
| 24 fps | 134 MHz | a few wrong pixels in 100,000 | coloured specks |
| 30 fps | 168 MHz | broken lines | broken lines and specks |

So the clock speed is the cause, and the edge that the device tree sets is the right one. The kernel's camera
driver only offers 15 and 30 fps for 1080p. `stream/camera-speed.sh` sets the clock for 20 fps after the stream
starts, with a margin below the first errors.

## 9. 5 megapixels froze the board, and files on the SD card were damaged

**Don't try 2592x1944 from the camera on a card with files you want to keep.** Streaming at that size froze the board in both
tests, with the camera clock at 168 MHz and at 42 MHz. Afterwards the file system on the SD card was damaged: several
inodes held the value `0x7e7e`, which looks like picture data. The likely cause is that the camera interface wrote
outside its buffers, but that isn't proven. The buffer sizes and addresses in the `sun6i-csi` driver add up for this
size, so the cause is still open. Nothing points to a fault in the card itself.

What does work, and what it needs:

- **The encoder handles 5 megapixels.** With a test pattern instead of the camera it reached 26.6 fps on the board,
  and the picture was correct.
- **Video memory:** the kernel sets aside 32 MB, and 2592x1944 needs about 46 MB. 1080p fits with less than 3 MB to
  spare.
- **Starting with more:** in the emulator, `cma=48M` ran out of memory while unpacking the normal initramfs. `cma=56M`
  started on the board without an initramfs, with `root=PARTUUID=...`.
- **Blocks held by the file system:** large buffers then still failed with error -16, because the ext4 journal held
  pages in that memory. Writing the journal out with the `EXT4_IOC_CHECKPOINT` ioctl first fixed it.

## Sound needs no patches any more

PINE64's documentation says sound needs special patches, which was true for kernel 5.13. In Armbian's 6.18.71:

- The device tree already switches the codec on, with the microphone on MIC1 (bias from MBIAS), the speaker on
  LINEOUT and its amplifier's enable pin on PG6. This is what Daniel Fullmer's old patch did.
- The V3's analog part uses the driver's H3 settings, which have MBIAS and LINEOUT, so his driver change isn't needed.

**Checked in the emulator:** the image's own kernel and device tree register the card "V3s Audio Codec", with a
capture and a playback device, and hold the amplifier's pin low.

**Checked on the board:** three 8-second recordings at 16 kHz while the video was streaming, with no gaps and with
speech in them. With 42 dB of microphone boost, quiet moments are at about -47 dB and speech from another part of the
room at -30 dB. Much of the noise is below 80 Hz, so `stream/src/sound.c` filters that out. The first half second
after switching on is a loud click.

**Speaker, checked on the board:** it works with the kernel's own driver, but only with "Line Out Source Playback Route" on
"Mono Differential". With "Stereo", the same sound on both channels gives silence. `talk/` has the measurements.

## 1080p can run out of video memory at the start

```
FAILED: start encoder input: Cannot allocate memory
```

The 1080p stream used 4 buffers of each kind, which nearly fill the 32 MB of video memory (CMA). The encoder needs a
few large unbroken blocks, so it can fail while several megabytes are still free in pieces. The mode test had passed
because it emptied the file caches before each run; the installed stream didn't.

**Seen on the board:** the installed stream failed this way at every restart.

**Checked in the emulator:** with 24 MB of video memory, 4 buffers give the same error with 7 MB free, and 3 buffers
work with 6 MB left. Above 1280x720 `cam264` now uses 3 buffers, which saves about 4 MB. The start script empties the
caches first, and if 1080p still doesn't fit, the stream starts at 720p.

**Checked on the board:** the corrected version streams 1080p with sound. `CmaFree` was 2024 kB at the start, but file
caches can also occupy that memory, so it isn't all in use by the video.

## Limits of the decoder

The decoder needs nothing beyond what the encoder needs: the same overlay switches it on. Seven clips with different
H.264 features were compared, pixel by pixel, with ffmpeg's software decoder. `decode/README.md` has the results.

### Wrong colours with extreme contrast

The first test used ffmpeg's `testsrc2` pattern with its pure colours. Two clips were right and four had small
patches of wrong colour, as small as 60 colour samples in a frame. The wrong rows were off by 96, 64, 32, 0, -32, -64
and so on, which is the slope of a prediction, not noise.

H.264 can predict an 8x8 colour block as a sloping plane. The slope comes from a sum V along the block's edge, as
(17 * V + 16) >> 5. With 8-bit pictures 17 * V can reach 43350, but the chip seems to keep only 15 bits and a sign:

```
if (17 * V > 32767)   the chip uses 17 * V - 32768
if (17 * V < -32768)  the chip uses 17 * V + 32768
```

The same goes for the horizontal sum H.

**Checked:** ffmpeg's decoder with this fault added gives the board's result exactly, for all six clips that the
board decoded, including the four wrong ones. The kernel driver has no setting for this.

It needs a colour change of more than three quarters of the full range within one block's edge. Pure test colours next to
each other do that. Pictures from a camera should almost never do. With weaker colours, every pixel is right.

### 1080p with many reference pictures doesn't fit

The decoder needs all its pictures at once, 3 MB each at 1080p, and the kernel sets aside 32 MB. GStreamer 1.24.2 asks
for the number of reference pictures plus 6, and two input buffers as big as a picture. The patch in `decode/` lowers
that to plus 3, and a third of the size.

With 1 reference picture, 1080p then works. With 4 it needs 7 pictures. That fits in the emulator, but on the
board the kernel had something of its own in the way each time, also after a restart:

```
cma: __cma_alloc: reserved: alloc failed, req-size: 765 pages, ret: -16
```

A larger reserve, such as `cma=48M` on the kernel's command line, might solve it. That isn't tested.
