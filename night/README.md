# Night vision

Switches the PineCube between day and night by itself, beside the live stream in `../stream`.
At night the infrared LEDs go on, the infrared filter moves out of the way and the picture turns
black and white.

    bash install.sh           install, as root on the board
    pinecam-night test        in a dark room, once: finds out how the LEDs and filter are wired
    pinecam-night status      what it is doing, and how much light it sees
    pinecam-night night       always night (or: day, auto)
    bash install.sh remove    remove it

The board has no light sensor, so the camera's own exposure, gain and brightness stand in for one.
At night the camera mostly sees its own LEDs. Before it returns to day, the LEDs therefore go off for
four seconds to see how much light there is without them. That can happen every 15 minutes when
something bright is close to the camera, and shows as a short dark moment in the video.

The LEDs are weak, so at night the camera also gets more time and gain: 5 frames a second instead of
15 or 20, and up to 64 times gain instead of 15.5. `NIGHT_FPS` in `/etc/default/pinecam-night` trades
brightness against motion blur.

The OV5640's automatic exposure drops the higher bits of exposures from 2048 lines on, so 2520 lines
turn into 472. When it reaches that limit and the picture is still dark, the program sets the longest
exposure itself, and hands back to the automatic exposure when something bright turns up.

The camera's I2C bus hung once while this program read it several times a second. It now makes about one
short transfer a second. If the bus hangs again, `restart-camera.sh` reloads the camera's driver and
restarts the stream. On the board that brought back a camera that had gone off.

## Wiring

| Part | Connection |
|---|---|
| Infrared LEDs | PB10 and PB12, in Linux `pine64:ir:led1` and `pine64:ir:led2` |
| Infrared filter | PB13 (GPIO 45), through a motor driver |

On the board this was made with, under Linux 6.18, the LEDs are on at `brightness` 0, and GPIO 45 is
low when the filter blocks infrared. In the dark the picture's brightness was 47 of 255 with the LEDs
on and the filter open, and 6 any other way. Descriptions elsewhere differ. `pinecam-night
test` measures it: in the dark, only LEDs that are on and an open filter together give a bright picture.

## Build

`make` builds `pinecam-night.tar.gz`. `make check` runs the switching logic through simulated days.
