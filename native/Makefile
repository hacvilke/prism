# PRISM - native build.  `make` gives you ./prism ; `make windows` needs mingw-w64.
CC      ?= cc
# Termux (and any box without a `cc` symlink) ships clang only: pick it up.
ifeq ($(origin CC),default)
  CC := $(shell command -v cc >/dev/null 2>&1 && echo cc || echo clang)
endif
CSTD    ?= -std=c99
WARN    ?= -Wall -Wextra -Wno-unused-parameter
OPT     ?= -O2
CFLAGS  ?= $(CSTD) $(WARN) $(OPT)
LDFLAGS ?=
LDLIBS  ?= -lm

SRC := app.c main.c util.c lexer.c parser.c mesh.c optimize.c render.c png.c deflate.c runtime.c \
       term.c win_key.c color.c sha256.c update.c tui.c
OBJ := $(SRC:.c=.o)

# CI writes version.h from the git tag; a plain checkout has none.  Taking it
# with wildcard() means make depends on it when it exists (so a stamped build
# actually recompiles) and does not complain when it does not.
VERSION_H := $(wildcard version.h)

# Termux has no /bin/sh; use bash when the system has it.
SH ?= $(shell command -v bash >/dev/null 2>&1 && echo bash || echo sh)
PY ?= python3

prism: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

%.o: %.c prism.h $(VERSION_H)
	$(CC) $(CFLAGS) -c -o $@ $<

# one-file amalgamation: easy to drop into any toolchain
prism_unity: prism_all.c
	$(CC) $(CFLAGS) -o $@ prism_all.c $(LDLIBS)

prism_all.c: $(SRC) prism.h
	@echo "/* PRISM unity build - generated, do not edit */" > $@
	@cat $(SRC) >> $@

# Cross-compiled Windows binary. Needs mingw-w64; on Windows itself use build.bat.
windows: prism.exe

prism.exe: $(SRC) prism.h
	@command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || \
	  { echo "mingw-w64 not installed - on Windows just run build.bat"; exit 1; }
	x86_64-w64-mingw32-gcc $(CSTD) $(OPT) -static -static-libgcc -o $@ $(SRC)

# Type-check the Win32 backend on a machine with no Windows SDK: test/inc has
# declaration-only stand-ins for <windows.h> and <io.h>.
wintest:
	@for f in $(SRC); do \
	  printf '  win32-check %-12s ' $$f; \
	  if $(CC) $(CSTD) $(WARN) -fsyntax-only -D_WIN32 -Itest/inc $$f 2>/tmp/wintest.err; then \
	    echo ok; \
	  else cat /tmp/wintest.err; exit 1; fi; \
	done
	@echo "  win32 backend type-checks clean"

check: prism
	@$(SH) check.sh

# build.bat, build.ps1, the Makefile and WINDOWS.md must compile the same
# sources.  They once did not: deflate.c and win_key.c were missing from both
# Windows scripts, which is a link error, not a portability nicety.
winsrc:
	$(PY) test/check_sources.py

# The Windows key mapping is portable C, so it is tested here, on any host.
winkeys: win_key.c test/test_win_keys.c prism.h
	$(CC) $(CSTD) $(WARN) -O1 -o test_win_keys test/test_win_keys.c win_key.c
	./test_win_keys
	@rm -f test_win_keys

# Palette reduction: 24-bit theme colours -> xterm-256 -> the classic 16.
# (1.0.0 got this wrong and painted a real Windows console teal.)
colortest: color.c test/test_color.c prism.h
	$(CC) $(CSTD) $(WARN) -O1 -I. -o test_color test/test_color.c color.c $(LDLIBS)
	./test_color
	@rm -f test_color

# The self-update layer: version compare, JSON scraping, header sniffing and
# the cache the TUI badge reads.  `updatetest-live` also hits the GitHub API.
updatetest: update.c sha256.c test/test_update.c prism.h
	$(CC) $(CSTD) $(WARN) -O1 -I. -o test_update test/test_update.c update.c sha256.c
	./test_update
	@rm -f test_update

updatetest-live: update.c sha256.c test/test_update.c prism.h
	$(CC) $(CSTD) $(WARN) -O1 -I. -o test_update test/test_update.c update.c sha256.c
	./test_update --live
	@rm -f test_update

# Interactive smoke test: drives the real UI through a pty (needs python3).
pty: prism
	$(PY) test/pty_smoke.py

# Cross-check the Android/Termux targets: same sources, bionic headers, no
# Android-specific code anywhere.  Point ANDROID_NDK_HOME at an unzipped NDK
# (r25 or newer) and this builds arm64-v8a, armeabi-v7a and x86_64.
ANDROID_NDK ?= $(ANDROID_NDK_HOME)
ANDROID_API ?= 24
# host tag of the NDK's prebuilt toolchain; override on an unusual host
ANDROID_HOST ?= $(shell uname -s | tr '[:upper:]' '[:lower:]')-x86_64
ANDROID_BIN := $(ANDROID_NDK)/toolchains/llvm/prebuilt/$(ANDROID_HOST)/bin
ANDROID_ABIS ?= aarch64-linux-android armv7a-linux-androideabi x86_64-linux-android
android:
	@test -n "$(ANDROID_NDK)" || \
	  { echo "set ANDROID_NDK_HOME to an unzipped NDK (r25+)"; exit 1; }
	@for abi in $(ANDROID_ABIS); do \
	  printf '  android %-26s ' $$abi; \
	  $(ANDROID_BIN)/$${abi}$(ANDROID_API)-clang $(CSTD) $(WARN) $(OPT) \
	    -o prism-$$abi $(SRC) -lm || exit 1; \
	  echo ok; \
	done
	@file prism-aarch64-linux-android

# Copy the Android cross-builds into ../prebuilt/ under the names install.sh uses.
prebuilt: android
	@cp prism-aarch64-linux-android ../prebuilt/prism-aarch64
	@cp prism-armv7a-linux-androideabi ../prebuilt/prism-armv7
	@cp prism-x86_64-linux-android ../prebuilt/prism-x86_64
	@ls -l ../prebuilt | sed 's/^/  /'

clean:
	rm -f $(OBJ) prism prism.exe prism_unity prism_all.c prism-*linux-android* test_win_keys test_update version.h

.PHONY: clean windows check wintest pty android prebuilt winkeys winsrc updatetest updatetest-live colortest
