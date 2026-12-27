# SPDX-License-Identifier: GPL-2.0
# Builds pinecam.tar.gz, ready to copy to the PineCube. Needs an ARM cross
# compiler and dtc: apt install gcc-arm-linux-gnueabihf device-tree-compiler
#
# For 1080p, first put the updated encoder driver (see ../kernel-patches) in
# driver/<kernel version>/sunxi-cedrus.ko. Without it the stream uses 720p.
CROSS_COMPILE ?= arm-linux-gnueabihf-
CFLAGS ?= -O2 -Wall -Wextra
DTC ?= dtc
BUILT = cam264 pinecube-video-engine.dtbo speed-test
FILES = $(BUILT) install.sh start-video-engine.sh camera-speed.sh pinecam-mode pinecam.service README.txt src \
	$(wildcard driver)

all: pinecam.tar.gz

cam264: $(addprefix src/,cam264.c rtsp.c rtsp.h sound.c sound.h mic.c mic.h)
	$(CROSS_COMPILE)gcc $(CFLAGS) -static -s -o $@ $(filter %.c,$^)

speed-test: src/camreg.c ../modes/test-1080p-speed.sh
	mkdir -p $@
	$(CROSS_COMPILE)gcc $(CFLAGS) -static -s -o $@/camreg src/camreg.c
	cp ../modes/test-1080p-speed.sh $@/
	touch $@

pinecube-video-engine.dtbo: src/pinecube-video-engine.dts
	$(DTC) -@ -W no-interrupts_property -I dts -O dtb -o $@ $<

pinecam.tar.gz: $(BUILT) $(wildcard *.sh src/* driver/*/*) pinecam-mode pinecam.service README.txt
	tar czf $@ --owner=0 --group=0 --transform 's,^,pinecam/,' $(FILES)

clean:
	rm -rf cam264 pinecube-video-engine.dtbo pinecam.tar.gz speed-test

.PHONY: all clean
