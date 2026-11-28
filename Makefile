# GTA VI Live Remote
#   make ps5     -> dist/gta6-live-remote.elf   (PS5 payload; needs PS5_PAYLOAD_SDK, see README)
#   make linux   -> dist/gta6-live-remote       (same program for a PC on the LAN; also what the tests use)
#   make test    -> builds linux + the call-stub test, runs every test (needs Node.js 20+)
#   make send PS5_HOST=192.168.1.20             (sends the payload to the console's ELF loader, port 9021)

SRC    := src/main.c src/http.c src/app.c src/mods.c src/json.c src/ps5rpc.c src/assets.S
HDR    := $(wildcard src/*.h)
ASSETS := $(wildcard web/*) $(wildcard defs/*.json)
CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers
PS5_HOST ?= ps5
PS5_PORT ?= 9021

.PHONY: all linux ps5 test send clean
all: linux

linux: dist/gta6-live-remote
dist/gta6-live-remote: $(SRC) $(HDR) $(ASSETS)
	@mkdir -p dist
	$(CC) $(CFLAGS) -Wno-format-truncation -I. -o $@ $(SRC) -lpthread

ps5: dist/gta6-live-remote.elf
dist/gta6-live-remote.elf: $(SRC) $(HDR) $(ASSETS)
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "PS5_PAYLOAD_SDK is not set (see README: Build)"; exit 1; }
	@mkdir -p dist
	$(PS5_PAYLOAD_SDK)/bin/prospero-clang $(CFLAGS) -I. -o $@ $(SRC)
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip $@

dist/thunk_test: test/thunk_test.c src/mods.c src/json.c src/ps5rpc.c $(HDR)
	@mkdir -p dist
	$(CC) -O2 -Wall -Wno-format-truncation -o $@ test/thunk_test.c src/mods.c src/json.c src/ps5rpc.c

test: dist/gta6-live-remote dist/thunk_test
	./dist/thunk_test
	node --test test/*.test.js

send: dist/gta6-live-remote.elf
	$(PS5_PAYLOAD_SDK)/bin/prospero-deploy -h $(PS5_HOST) -p $(PS5_PORT) $<

clean:
	rm -rf dist
