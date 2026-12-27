# Builds pinecam.tar.gz, ready to copy to the PineCube. Needs an ARM cross
# compiler and dtc: apt install gcc-arm-linux-gnueabihf device-tree-compiler
CROSS_COMPILE ?= arm-linux-gnueabihf-
CFLAGS ?= -O2 -Wall -Wextra
DTC ?= dtc
FILES = cam264 pinecube-video-engine.dtbo install.sh start-video-engine.sh pinecam.service README.txt src

all: pinecam.tar.gz

cam264: src/cam264.c src/rtsp.c src/rtsp.h
	$(CROSS_COMPILE)gcc $(CFLAGS) -static -s -o $@ src/cam264.c src/rtsp.c

pinecube-video-engine.dtbo: src/pinecube-video-engine.dts
	$(DTC) -@ -W no-interrupts_property -I dts -O dtb -o $@ $<

pinecam.tar.gz: $(filter-out src,$(FILES))
	tar czf $@ --owner=0 --group=0 --transform 's,^,pinecam/,' $(FILES)

clean:
	rm -f cam264 pinecube-video-engine.dtbo pinecam.tar.gz

.PHONY: all clean
