# Draft post for the PINE64 community

**Not sent.** For the PineCube section of the [PINE64 forum](https://forum.pine64.org/), or the wiki.

---

**Title:** PineCube: hardware H.264 encoding from the camera works, with a live RTSP stream

The PineCube's hardware video encoder now works on a current Armbian kernel (6.18). My board streams its
camera live at 1280x720 and 30 fps, using about 17% of the CPU. You can open the stream in VLC.

Three things were in the way:

- The published Armbian image doesn't boot, because the kernel has outgrown its place in memory. A script fixes
  the image.
- Ethernet doesn't come up without a MAC address in the device tree.
- The video engine isn't in the device tree at all, so its driver never starts. An overlay adds it.

The encoder driver itself is the work of Bootlin and the Armbian contributors. I only had to connect it.

H.264 decoding should work through the same fix, but I haven't tested it on the board yet.

Code, fixes and a write-up: *(link, once the repository is public)*
