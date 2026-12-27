PineCube live stream
====================

Sends the PineCube's camera over the network as H.264, 1280x720 at 30 frames a
second. The video engine does the compression, so the processor stays free.

Install, as root on the PineCube:   bash install.sh
Remove:                             bash install.sh remove
Settings:                           /etc/default/pinecam
                                    then: systemctl restart pinecam
Log:                                journalctl -u pinecam

The installer prints the address to open in VLC. The address holds a password.
The video itself is not encrypted, so keep it on your own network.

The camera records all the time while the service runs, but nothing is stored
and nothing leaves the board until somebody watches. Up to 4 can watch at once.

Needs a kernel with the cedrus H.264 encoder (Armbian "current" 6.18 has it).
Source code is in src/.
