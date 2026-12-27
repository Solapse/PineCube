# H.264 decoding

The video engine that encodes the camera can also decode H.264. The overlay and driver of the live stream already
switch the decoder on. This folder tests it: seven clips are decoded on the board, and every pixel is compared with
ffmpeg's software decoder.

## Run the test

Install the live stream in `../stream` first. Then, on a Linux PC:

```
decode/make-clips.sh
decode/build-player.sh
tar czf decode.tar.gz --exclude=player-build decode
scp decode.tar.gz root@<address>:
ssh root@<address> "tar xzf decode.tar.gz && bash decode/test-decoder.sh"
```

The live stream stops during the test and starts again at the end. Nothing is installed: the player is GStreamer in
the folder `player/`, and it goes when you delete the folder.

## Results

On a real PineCube with Armbian's kernel 6.18.71:

| Clip | Picture | Speed |
|---|---|---|
| 720p, key frames only | every pixel right | 185 fps |
| 720p Baseline | every pixel right | 224 fps |
| 720p Main, CABAC, B-frames | every pixel right | 179 fps |
| 720p High, 8x8 transform | every pixel right | 177 fps |
| 720p High, interlaced (MBAFF) | every pixel right | 178 fps |
| 1080p High, 1 reference picture | every pixel right | 91 fps |
| 1080p High, 4 reference pictures | not enough video memory | |

The speed is for decoding alone. Reading or showing the pictures takes extra time.

`make-clips.sh` makes clips with the same settings as the ones measured here, but not the same files.

See [the findings](../docs/findings.md#limits-of-the-decoder) for the two limits: memory at 1080p, and wrong colours
with extreme test patterns.

## Use it for something else

In `player/`, or with GStreamer from your distribution, the decoder is the element `v4l2slh264dec`:

```
filesrc location=video.h264 ! h264parse ! v4l2slh264dec ! ...
```
