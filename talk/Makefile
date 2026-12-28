# SPDX-License-Identifier: GPL-2.0
# Builds pinecam-talk.tar.gz, ready to copy to the PineCube. Needs an ARM cross
# compiler: apt install gcc-arm-linux-gnueabihf
CROSS_COMPILE ?= arm-linux-gnueabihf-
CFLAGS ?= -O2 -Wall -Wextra
SRC = $(addprefix src/,main.c voice.c speaker.c measure.c)
HEADERS = $(wildcard src/*.h)
FILES = pinecam-talkd pinecam-talk pinecam-talk.service install.sh speech.al README.md page src

all: pinecam-talk.tar.gz

pinecam-talkd: $(SRC) $(HEADERS)
	$(CROSS_COMPILE)gcc $(CFLAGS) -static -s -o $@ $(SRC) -lm

# The same program for a PC, with a file instead of the speaker
fake-talkd: $(SRC) $(HEADERS) test/fake-speaker.c
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -o $@ $(filter-out src/speaker.c,$(SRC)) test/fake-speaker.c -lm

check: fake-talkd $(wildcard test/*.c src/*)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o check-voice test/check-voice.c src/voice.c -lm
	./check-voice
	$(CC) $(CFLAGS) -fsanitize=address,undefined -Wl,--wrap=open,--wrap=ioctl -o check-mixer test/check-mixer.c src/speaker.c
	./check-mixer
	python3 test/check-network.py

pinecam-talk.tar.gz: $(FILES) $(wildcard src/* page/*)
	tar czf $@ --owner=0 --group=0 --transform 's,^,pinecam-talk/,' $(FILES)

clean:
	rm -f pinecam-talkd fake-talkd check-voice check-mixer pinecam-talk.tar.gz

.PHONY: all check clean
