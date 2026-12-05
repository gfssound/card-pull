# Command-line tool (macOS, Linux) and the Windows/Linux desktop app (no Swift needed).
#   make             the cardpull command-line tool
#   make desktop     Card Pull for Windows/Linux: build/card-pull (or build/CardPull.exe)
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE

# The number this build reports: the higher of VERSION and the release tag it's built on
# (tools/build_version.sh), so a build from source matches the release from the same commit.
APP_VERSION    := $(shell sh tools/build_version.sh)
APP_VERSION_RC := $(shell echo $(APP_VERSION) | awk -F. '{ printf "%d,%d,%d,%d", $$1, $$2, $$3, $$4 }')
VERSION_DEFS    = -DCP_VERSION_BUILD=$(APP_VERSION) -DCP_VERSION_BUILD_RC=$(APP_VERSION_RC)

CORE = Sources/CardPullCore/cardpull.c Sources/CardPullCore/trx.c Sources/CardPullCore/conform.c Sources/CardPullCore/encode.c Sources/CardPullCore/postreport.c
HDRS = Sources/CardPullCore/include/cardpull.h Sources/CardPullCore/cp_internal.h
LAME_SRC = $(wildcard Sources/LAME/src/*.c)
LAME_OBJ = $(patsubst Sources/LAME/src/%.c,build/lame/%.o,$(LAME_SRC))
FRAMEWORKS = $(shell [ "$$(uname)" = Darwin ] && echo "-framework AudioToolbox -framework CoreFoundation")

cardpull: Sources/cardpull/main.c $(CORE) $(HDRS) Sources/CardPullCore/include/cp_version.h build/version.stamp build/libmp3lame.a
	$(CC) $(CFLAGS) $(VERSION_DEFS) -ffp-contract=off -ISources/CardPullCore/include -ISources/LAME/include -o $@ Sources/cardpull/main.c $(CORE) build/libmp3lame.a -lm -lpthread $(FRAMEWORKS)

# LAME 3.100 encoder (LGPL, see Sources/LAME/COPYING)
build/lame/%.o: Sources/LAME/src/%.c
	@mkdir -p build/lame
	$(CC) -O2 -w -DHAVE_CONFIG_H -ISources/LAME/src -ISources/LAME/include -c $< -o $@

build/libmp3lame.a: $(LAME_OBJ)
	ar rcs $@ $^

# ---- desktop app (Windows / Linux): a local web window around the core
DESKTOP = Sources/desktop/app.c Sources/desktop/server.c Sources/desktop/ui_html.c
ifeq ($(OS),Windows_NT)
  DESKTOP_EXE  = build/CardPull.exe
  DESKTOP_RES  = build/cardpull_res.o
  DESKTOP_LIBS = $(DESKTOP_RES) -lws2_32 -lshell32 -lpthread -mwindows -static
  DESKTOP_STD  = -std=gnu11
else
  DESKTOP_EXE  = build/card-pull
  DESKTOP_RES  =
  DESKTOP_LIBS = -lpthread -rdynamic          # -rdynamic: function names in crash reports
  DESKTOP_STD  = -std=gnu11 -D_DEFAULT_SOURCE
endif

# The commit this build comes from, so the app can tell when GitHub has a newer one.
ifneq ($(GITHUB_SHA),)
  GIT_COMMIT := $(shell echo $(GITHUB_SHA) | cut -c1-7)
else
  GIT_COMMIT := $(shell git rev-parse --short=7 HEAD 2>/dev/null)
endif
ifeq ($(GIT_COMMIT),)
  GIT_COMMIT := local
endif

desktop: $(DESKTOP_EXE)

Sources/desktop/ui_html.c: Sources/desktop/ui.html
	python3 tools/embed_ui.py

build/cardpull_res.o: Resources/windows/cardpull.rc Resources/windows/cardpull.ico Resources/windows/cardpull.manifest Sources/CardPullCore/include/cp_version.h build/version.stamp
	@mkdir -p build
	windres $(VERSION_DEFS) Resources/windows/cardpull.rc -O coff -o $@

$(DESKTOP_EXE): $(DESKTOP) Sources/desktop/desktop.h Sources/CardPullCore/include/cp_version.h build/version.stamp $(CORE) $(HDRS) build/libmp3lame.a $(DESKTOP_RES)
	@mkdir -p build
	$(CC) -O2 -Wall -Wextra -Wno-format-truncation $(DESKTOP_STD) -DCARD_PULL_COMMIT=\"$(GIT_COMMIT)\" $(VERSION_DEFS) -ffp-contract=off -ISources/CardPullCore/include -ISources/CardPullCore -ISources/desktop -ISources/LAME/include \
	  -o $@ $(DESKTOP) $(CORE) build/libmp3lame.a -lm $(DESKTOP_LIBS) $(FRAMEWORKS)

app:
	./build_app.sh

clean:
	rm -rf cardpull build .build

.PHONY: app clean desktop

# Rebuild when the version number changes (a new release tag, or VERSION edited).
build/version.stamp: FORCE
	@mkdir -p build; [ "$$(cat $@ 2>/dev/null)" = "$(APP_VERSION)" ] || echo "$(APP_VERSION)" > $@
.PHONY: FORCE
FORCE:
