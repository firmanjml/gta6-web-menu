# GTA VI Web Menu
#   make ps5     -> dist/gta6-web-menu.elf   (PS5 payload; needs PS5_PAYLOAD_SDK, see README)
#   make linux   -> dist/gta6-web-menu       (same program for a PC on the LAN; also what the tests use)
#   make test    -> builds linux + the call-stub test, runs every test (needs Node.js 20+)
#   make send PS5_HOST=192.168.1.20             (sends the payload to the console's ELF loader, port 9021)

# the mod engine (also linked into the native tests), then the program around it
ENGINE := src/mods.c src/nativecall.c src/game.c src/stamina.c src/vehicle.c src/ped.c src/wanted.c src/weapon.c \
          src/money.c src/json.c src/ps5rpc.c
SRC    := src/main.c src/http.c src/app.c $(ENGINE) src/assets.S
HDR    := $(wildcard src/*.h) $(wildcard src/stubs/*.h)
ASSETS := $(wildcard web/*) $(wildcard defs/*.json)
CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers
PS5_HOST ?= ps5
PS5_PORT ?= 9021

.PHONY: all linux ps5 test send clean
all: linux

linux: dist/gta6-web-menu
dist/gta6-web-menu: $(SRC) $(HDR) $(ASSETS)
	@mkdir -p dist
	$(CC) $(CFLAGS) -Wno-format-truncation -I. -o $@ $(SRC) -lpthread

ps5: dist/gta6-web-menu.elf
dist/gta6-web-menu.elf: $(SRC) $(HDR) $(ASSETS)
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "PS5_PAYLOAD_SDK is not set (see README: Build)"; exit 1; }
	@mkdir -p dist
	$(PS5_PAYLOAD_SDK)/bin/prospero-clang $(CFLAGS) -I. -o $@ $(SRC)
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip $@

# native tests. Two link the engine; cash_refresh_test replaces the ps5debug client with its own memory.
ENGINE_TESTS := thunk_test ped_stub_test cash_refresh_test
STUB_TESTS   := cash_bindings_stub_test ped_create_stub_test wanted_clear_stub_test weapon_give_stub_test wanted_six_stub_test
TESTS        := $(ENGINE_TESTS) $(STUB_TESTS)
dist/cash_refresh_test: LDFLAGS += -Wl,--wrap=rpc_connected,--wrap=rpc_read,--wrap=rpc_write_raw,--wrap=rpc_write_verified,--wrap=rpc_bp_catch

$(ENGINE_TESTS:%=dist/%): dist/%: test/%.c $(ENGINE) $(HDR)
	@mkdir -p dist
	$(CC) $(CFLAGS) -Wno-format-truncation -o $@ $< $(ENGINE) $(LDFLAGS)

$(STUB_TESTS:%=dist/%): dist/%: test/%.c $(HDR)
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ $<

test: dist/gta6-web-menu $(TESTS:%=dist/%)
	@set -e; for t in $(TESTS); do ./dist/$$t; done
	node --test test/*.test.js

send: dist/gta6-web-menu.elf
	$(PS5_PAYLOAD_SDK)/bin/prospero-deploy -h $(PS5_HOST) -p $(PS5_PORT) $<

clean:
	rm -rf dist
