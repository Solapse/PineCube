# SPDX-License-Identifier: GPL-2.0
# Builds pinecam-night.tar.gz, ready to copy to the PineCube. Needs an ARM cross
# compiler: apt install gcc-arm-linux-gnueabihf
CROSS_COMPILE ?= arm-linux-gnueabihf-
CFLAGS ?= -O2 -Wall -Wextra
FILES = pinecam-nightd pinecam-night pinecam-night.service install.sh restart-camera.sh README.md src

all: pinecam-night.tar.gz

pinecam-nightd: src/main.c src/night.c src/night.h
	$(CROSS_COMPILE)gcc $(CFLAGS) -static -s -o $@ $(filter %.c,$^)

check: src/simulate.c src/night.c src/night.h
	$(CC) $(CFLAGS) -o simulate $(filter %.c,$^)
	./simulate

pinecam-night.tar.gz: $(FILES) $(wildcard src/*)
	tar czf $@ --owner=0 --group=0 --transform 's,^,pinecam-night/,' $(FILES)

clean:
	rm -f pinecam-nightd simulate pinecam-night.tar.gz

.PHONY: all check clean
