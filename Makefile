# Command-line tool only (no Swift needed). Works on macOS and Linux.
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE

CORE = Sources/CardPullCore/cardpull.c Sources/CardPullCore/trx.c Sources/CardPullCore/conform.c Sources/CardPullCore/encode.c
HDRS = Sources/CardPullCore/include/cardpull.h Sources/CardPullCore/cp_internal.h
LAME_SRC = $(wildcard Sources/LAME/src/*.c)
LAME_OBJ = $(patsubst Sources/LAME/src/%.c,build/lame/%.o,$(LAME_SRC))
FRAMEWORKS = $(shell [ "$$(uname)" = Darwin ] && echo "-framework AudioToolbox -framework CoreFoundation")

cardpull: Sources/cardpull/main.c $(CORE) $(HDRS) build/libmp3lame.a
	$(CC) $(CFLAGS) -ffp-contract=off -ISources/CardPullCore/include -ISources/LAME/include -o $@ Sources/cardpull/main.c $(CORE) build/libmp3lame.a -lm $(FRAMEWORKS)

# LAME 3.100 encoder (LGPL, see Sources/LAME/COPYING)
build/lame/%.o: Sources/LAME/src/%.c
	@mkdir -p build/lame
	$(CC) -O2 -w -DHAVE_CONFIG_H -ISources/LAME/src -ISources/LAME/include -c $< -o $@

build/libmp3lame.a: $(LAME_OBJ)
	ar rcs $@ $^

app:
	./build_app.sh

clean:
	rm -rf cardpull build .build

.PHONY: app clean
