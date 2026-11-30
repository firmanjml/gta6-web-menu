# GTA VI Web Menu
#   make ps5     -> dist/gta6-web-menu.elf   (PS5 payload; needs PS5_PAYLOAD_SDK, see README)
#   make linux   -> dist/gta6-web-menu       (same program for a PC on the LAN; also what the tests use)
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

dist/thunk_test: test/thunk_test.c src/mods.c src/json.c src/ps5rpc.c $(HDR)
	@mkdir -p dist
	$(CC) -O2 -Wall -Wno-format-truncation -o $@ test/thunk_test.c src/mods.c src/json.c src/ps5rpc.c

dist/cash_refresh_test: test/cash_refresh_test.c src/mods.c src/json.c src/ps5rpc.c $(HDR)
	@mkdir -p dist
	$(CC) $(CFLAGS) -Wno-format-truncation -o $@ test/cash_refresh_test.c src/mods.c src/json.c src/ps5rpc.c -Wl,--wrap=rpc_connected,--wrap=rpc_read,--wrap=rpc_write_raw,--wrap=rpc_write_verified,--wrap=rpc_bp_catch

dist/ped_stub_test: test/ped_stub_test.c src/mods.c src/json.c src/ps5rpc.c $(HDR)
	@mkdir -p dist
	$(CC) $(CFLAGS) -Wno-format-truncation -o $@ test/ped_stub_test.c src/mods.c src/json.c src/ps5rpc.c

dist/cash_bindings_stub_test: test/cash_bindings_stub_test.c src/stub_cash_bindings.h
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ test/cash_bindings_stub_test.c

dist/ped_create_stub_test: test/ped_create_stub_test.c src/stub_ped_create.h src/ped_create.h
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ test/ped_create_stub_test.c

dist/wanted_clear_stub_test: test/wanted_clear_stub_test.c src/stub_wanted_clear.h src/wanted_clear.h
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ test/wanted_clear_stub_test.c

dist/weapon_give_stub_test: test/weapon_give_stub_test.c src/stub_weapon_give.h src/weapon_give.h
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ test/weapon_give_stub_test.c

dist/wanted_six_stub_test: test/wanted_six_stub_test.c src/stub_wanted_six.h src/wanted_six.h
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ test/wanted_six_stub_test.c

test: dist/gta6-web-menu dist/thunk_test dist/cash_refresh_test dist/ped_stub_test dist/cash_bindings_stub_test dist/ped_create_stub_test dist/wanted_clear_stub_test dist/weapon_give_stub_test dist/wanted_six_stub_test
	./dist/thunk_test
	./dist/cash_refresh_test
	./dist/cash_bindings_stub_test
	./dist/ped_stub_test
	./dist/ped_create_stub_test
	./dist/wanted_clear_stub_test
	./dist/weapon_give_stub_test
	./dist/wanted_six_stub_test
	node --test test/*.test.js

send: dist/gta6-web-menu.elf
	$(PS5_PAYLOAD_SDK)/bin/prospero-deploy -h $(PS5_HOST) -p $(PS5_PORT) $<

clean:
	rm -rf dist
