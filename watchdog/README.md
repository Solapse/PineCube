# Restart after a freeze

A small service that uses the chip's hardware watchdog. While the board is healthy it tells the watchdog so every
4 seconds. If the kernel freezes, the watchdog resets the board 16 seconds later. If nothing can be read from the SD
card for 3 minutes, the service stops on purpose, with the same result.

    bash install.sh           install, as root on the board
    bash install.sh test      freeze the board on purpose, to see it come back
    bash install.sh remove    remove it

On a real PineCube, `install.sh test` crashed the kernel once and the board came back by itself. The SD card check
has only run on a PC, with a file in place of the card.

It doesn't notice when only the stream stops. `pinecam` and `pinecam-night` restart that themselves.

systemd can also feed the watchdog (`RuntimeWatchdogSec`), but not during `systemctl daemon-reload`. In an emulator
(QEMU's `orangepi-pc`) that took 35 seconds, and the watchdog reset a healthy board.

`make` builds `pinecam-watchdog.tar.gz` and needs `gcc-arm-linux-gnueabihf`. `make check` tests the card check on a PC.
