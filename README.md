# PineCube: hardware H.264 video on Linux

The [PineCube](https://pine64.org/devices/pinecube/) is a small IP camera board with an Allwinner/Sochip S3
(V3s family), 128 MB of memory and an OV5640 camera. The chip has a hardware H.264 encoder and decoder, but
Linux on this board doesn't use them.

This repository makes the encoder work on Armbian. The camera streams live over the network as 1080p H.264
with sound, and the video engine does the compression.

It was tested on one PineCube, and is an independent project, not one by PINE64 or Armbian.

## What works

Measured on a real PineCube with Armbian (kernel 6.18.71):

| Mode | Picture | Frame rate reached | CPU, recording to a file |
|---|---|---|---|
| 640x480 at 60 fps | good | 60.8 | 15% |
| 1280x720 at 30 fps | good | 30.7 | 12% |
| 1920x1080 at 15 fps | good, most detail | 15.1 | 18% |
| 1920x1080 at 20 fps | good | 20.3 | 13%, at a lower quality |
| 1920x1080 at 30 fps | broken: coloured lines in every frame | 31.2 | 32% |
| 2592x1944 | froze the board and likely damaged files on the SD card, see [findings](docs/findings.md) | none | none |

The live stream works in VLC over RTSP, with sound, and starts by itself after a reboot. At 720p and 30 fps it
uses about 17% of the CPU.

The encoder itself takes 6.2 ms for a 720p frame and 13.7 ms for a 1080p frame. That allowed 130 and 57
frames a second with test pictures. The camera is the limit, not the encoder.

The CPU use depends on the amount of data more than on the picture size: 720p at 30 fps takes 12% at
4 Mbit/s, and 61% at 24 Mbit/s. A dark room makes a noisy picture, which needs more data.

For 1080p the camera uses only the middle of its sensor, so 720p shows more of the room.

The built-in microphone works with Armbian's own kernel. The stream carries it as G.711 A-law (PCMA, 8 kHz mono),
which needs hardly any CPU and plays in browsers over WebRTC as it is.

The decoder works too, at about 180 frames a second for 720p and 90 for 1080p, and its pictures match a software
decoder to the last bit. [decode/](decode/README.md) has the test, the results and two limits: extreme test colours, and
memory at 1080p.

Night vision works with the board's own infrared LEDs: in the dark it switches them on, moves the infrared filter
out of the way and goes to black and white at 5 frames a second. It has run through one night so far:
[night/](night/README.md).

You can talk through the speaker from a PC's browser: [talk/](talk/README.md).

If the board freezes, it can restart by itself, with the chip's hardware watchdog: [watchdog/](watchdog/README.md).

There's a design for a 3D-printed case, with a shelf stand and a mount for under a porch roof: [case/](case/README.md).
The current version hasn't been printed yet.

## Use it

You need a Linux PC to build with, a microSD card and Ethernet.

1. **Get a system that boots.** The published Armbian image stops in the bootloader on this board.
   `boot-fix/fix-image.sh image.img.xz fixed.img` makes a copy that boots. Write that to the card.
2. **Build the encoder driver** (optional, only for 1080p): `kernel-patches/build-driver.sh` explains how. Without
   it the stream uses 720p.
3. **Build the stream:** `make -C stream` (needs `gcc-arm-linux-gnueabihf` and `device-tree-compiler`).
4. **Install it** on the PineCube:

   ```
   scp stream/pinecam.tar.gz root@<address>:
   ssh root@<address> "tar xzf pinecam.tar.gz && bash pinecam/install.sh"
   ```

   It prints an `rtsp://` address for VLC, with a random password. The video isn't encrypted, so keep it
   on your own network.

The lens has manual focus: turn it while you watch the stream.

The microphone's volume is `SOUND` in `/etc/default/pinecam`, 1 to 10, or 0 for no sound. Then run
`systemctl restart pinecam`.

To change the picture size, run `pinecam-mode 1080p`, `pinecam-mode 1080p20` (20 fps), `pinecam-mode 720p`
or `pinecam-mode 480p` on the board. The driver for 1080p only fits the kernel version it was built for, so build it
again after a kernel update.

Don't run `apt upgrade` before you have a copy of the card. Nobody has checked that the boot fix survives a
new kernel or bootloader.

## What was wrong

[docs/findings.md](docs/findings.md) explains each fault and how it was found. In short:

1. Mainline and Armbian device trees for the V3s have no node for the video engine, so its driver never starts.
2. The node alone isn't enough. The video engine sees memory at address 0, not 0x40000000, and needs an MBUS
   node that says so.
3. Armbian's image puts the device tree where the kernel now ends, so U-Boot refuses to boot.
4. The Ethernet port never appears, because nothing gives it a MAC address.

## What's here

| Folder | Contents |
|---|---|
| `stream/` | The encoder program (`cam264`), its small RTSP server, the device tree overlay and the installer |
| `talk/` | The service and the web page for talking through the speaker |
| `night/` | The service that switches between day and night |
| `watchdog/` | The service that restarts the board after a freeze |
| `decode/` | The test of the H.264 decoder, and a player that uses it |
| `case/` | A 3D-printed case with two mounts: files to print, and the design |
| `modes/` | Tests to run on the board: every camera mode, and 1080p above 15 fps |
| `boot-fix/` | The script that repairs an Armbian image |
| `kernel-patches/` | The device tree change for mainline Linux, and an encoder driver change for Armbian 6.18 |
| `docs/` | What was wrong, and how it was found |

## Limits

- The encoder has no rate control. `cam264` adjusts the quality once a second to stay below a set bit rate.
- The encoder driver is in Armbian's kernels (6.18 and later), not in mainline Linux.
- 1080p needs the updated driver in `kernel-patches/`.

## Credits

The encoder driver is by Paul Kocialkowski (Bootlin), brought to Armbian by Klebiano and Stefan Dej. The
video engine driver, cedrus, is by Bootlin and others. The device tree nodes follow Martin Cerveny's V3s
patches from November 2020 and Bootlin's `cedrus/h264-encoding` branch.

Most of the new code and the write-up were made with Claude, Anthropic's AI model, and tested on real hardware.

## Licence

[GPL-2.0](LICENSE). You may also use the device tree files in `stream/src/` and `boot-fix/` under the MIT licence.
The GStreamer patch in `decode/` is under GStreamer's own licence, LGPL-2.1 or later.
