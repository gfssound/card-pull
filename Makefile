# Command-line tool only (no Swift needed). Works on macOS and Linux.
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE

cardpull: Sources/cardpull/main.c Sources/CardPullCore/cardpull.c Sources/CardPullCore/include/cardpull.h
	$(CC) $(CFLAGS) -ISources/CardPullCore/include -o $@ Sources/cardpull/main.c Sources/CardPullCore/cardpull.c -lm

app:
	./build_app.sh

clean:
	rm -rf cardpull build .build

.PHONY: app clean
