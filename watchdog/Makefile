# SPDX-License-Identifier: GPL-2.0
CC = arm-linux-gnueabihf-gcc
CFLAGS = -O2 -Wall -Wextra -static -pthread

pinecam-watchdog.tar.gz: pinecam-watchdogd install.sh pinecam-watchdog.service
	tar czf $@ --transform 's,^,pinecam-watchdog/,' --owner=0 --group=0 $^

pinecam-watchdogd: src/watchdog.c
	$(CC) $(CFLAGS) -s -o $@ $<

# On a PC: a file stands in for the watchdog, and the "card" goes away halfway
check: src/watchdog.c
	gcc -O2 -Wall -Wextra -pthread -DDEVICE='"check.dog"' -DCARD_SECONDS=1 -DCARD_LIMIT=6 -o check.bin $<
	truncate -s 0 check.dog; truncate -s 8192 check.card
	./check.bin check.card > check.log 2>&1 & p=$$!; sleep 9; ! grep stopped check.log && \
	rm check.card && sleep 12; kill $$p; grep "card stopped answering" check.log
	./check.bin check.card > check.log 2>&1 & p=$$!; sleep 9; kill $$p; sleep 5; \
	! grep "card stopped" check.log && grep "switched off" check.log && grep -q V check.dog
	rm -f check.*

clean:
	rm -f pinecam-watchdogd pinecam-watchdog.tar.gz check.*

.PHONY: check clean
