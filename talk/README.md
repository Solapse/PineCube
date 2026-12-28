# Talking through the PineCube's speaker

A small service beside the live stream in `../stream`. It receives sound over the network and plays it on the
PineCube's speaker. The stream's program isn't changed or restarted.

    bash install.sh           install, as root on the board
    pinecam-talk test         finds out how the speaker is wired, and measures it
    pinecam-talk speech       speaks a sentence from the board itself, after 20 seconds
    pinecam-talk volume 8     1 to 10, in steps of 3 dB
    pinecam-talk status       what it is doing
    bash install.sh remove    remove it

Works on a real PineCube: speech from a PC was understood at the camera. See "What is tested" below.

## How to talk

The service is an RTSP server on port 8570, with the stream's name and password. It has one sound track, which the
client sends to: the "back channel" of the ONVIF streaming specification, with G.711. VLC can't send sound, but
[go2rtc](https://github.com/AlexxIT/go2rtc) can, and Frigate and Home Assistant use that. Give it both addresses:

```yaml
streams:
  pinecube:
    - rtsp://pine:password@address:8554/
    - rtsp://pine:password@address:8570/
```

`pinecam-talk go2rtc` prints a complete `go2rtc.yaml` with the right address and password. Put the folder `page` next to
it, start go2rtc there and open `http://localhost:1984/`. The page shows the picture, lets you choose a microphone, shows
its level, and has a button to hold while you talk. Browsers only give the microphone to pages on `localhost` or with
HTTPS.

go2rtc can also play a file on the speaker, for announcements.

## What it does with the sound

- Only sound above about -45 dB is played, so the speaker is silent between sentences. The amplifier is on only
  while somebody is connected with a microphone.
- Quiet voices are raised by up to 18 dB. `pinecam-talk status` shows how loud the sound was when it arrived.
- Up to 4 can be connected. One is heard at a time: the first to speak, until a second of quiet.
- While somebody talks, the PineCube's microphone is turned down, and about 0.4 s after that up again. Otherwise they
  would hear themselves, and it could howl. It makes talking one way at a time, as with a walkie-talkie.
  `TALK_OPTIONS=` in `/etc/default/pinecam-talk` turns that off.
- Sound waits about 0.3 s on the board, because go2rtc sends it in blocks of 0.13 s. If more than 0.6 s piles up, the
  oldest is dropped.

## The hardware

The kernel's own driver does everything: the chip's line output goes to an AW8155 amplifier, and the driver switches
that on through pin PG6. It waits 0.7 s after that, so the service switches the speaker on when somebody connects, not at the
first word.

The amplifier plays the difference between the left and right output, so the same sound on both gives silence. The
line output has to be set to "Mono Differential" (`WIRING=1`). `pinecam-talk test` found that on a real board: the
microphone heard -61 dB that way, and nothing with "Stereo". It also measured the small speaker, which has almost
nothing at 300 Hz and is 12 dB down at 800 Hz.

The microphone and the speaker share a clock, so both run at 8000 samples a second. The playback buffer is the
one that the driver sets aside at boot, so it takes no video memory from the stream.

## What is tested

- **On a PC:** speech from Chrome's microphone, through go2rtc 1.11.0, arrives in this program without gaps. A file stood
  in for the speaker. `make check` covers the network, the voice detection, the measurement and the microphone's
  setting.
- **In the emulator, with the board's own Armbian system:** it installs, starts and removes cleanly, and uses less than
  1.5 MB of memory. When somebody connects, the kernel switches on the whole path to the speaker and PG6, and off again
  5 seconds afterwards. When nothing plays, because the emulator has no sound chip, it gives up without crashing.
- **On a real PineCube:** it installs beside the stream, finds the wiring, speaks the test sentence, and plays a voice from
  a PC's browser clearly enough to be understood, at volume 9.
- **Not tested:** whether switching the microphone's amplifier clicks, whether the stream keeps its frame rate meanwhile,
  and Frigate.

## Build and test

`make` builds `pinecam-talk.tar.gz`. `make check` runs the program on a PC, with a file instead of the speaker.
