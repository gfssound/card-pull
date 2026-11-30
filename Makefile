# Command-line tool only (no Swift needed). Works on macOS and Linux.
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE

CORE = Sources/CardPullCore/cardpull.c Sources/CardPullCore/trx.c Sources/CardPullCore/conform.c
HDRS = Sources/CardPullCore/include/cardpull.h Sources/CardPullCore/cp_internal.h

cardpull: Sources/cardpull/main.c $(CORE) $(HDRS)
	$(CC) $(CFLAGS) -ffp-contract=off -ISources/CardPullCore/include -o $@ Sources/cardpull/main.c $(CORE) -lm

app:
	./build_app.sh

clean:
	rm -rf cardpull build .build

.PHONY: app clean
