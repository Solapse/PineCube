PineCube live stream
====================

Sends the PineCube's camera over the network as H.264, with sound from its
microphone as G.711 (PCMA). The video engine does the video compression, so the
processor stays free.

Install, as root on the PineCube:   bash install.sh
Remove:                             bash install.sh remove
Picture size:                       pinecam-mode 1080p   (or 1080p20, 720p, 480p)
Sound:                              SOUND= in the settings, 1 to 10, or 0 for none
Settings:                           /etc/default/pinecam
                                    then: systemctl restart pinecam
Log:                                journalctl -u pinecam

The installer prints the address to open in VLC. The address holds a password.
The video itself is not encrypted, so keep it on your own network.

The camera records all the time while the service runs, but nothing is stored
and nothing leaves the board until somebody watches. Up to 4 can watch at once.

1080p has the most detail, at 15 or 20 frames a second. The camera uses only the
middle of its sensor for it, so 720p and 480p show more of the room.

Needs a kernel with the cedrus H.264 encoder (Armbian "current" 6.18 has it).
1080p also needs the updated driver in driver/, which is for one kernel version.
On any other kernel the stream falls back to 720p.
Source code is in src/.
