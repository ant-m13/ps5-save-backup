VERSION := $(shell cat VERSION)
CC ?= cc
SDK ?= /opt/ps5-payload-sdk
PREFIX := $(SDK)/target/user/homebrew
PARSERS := $(CURDIR)/.deps/parsers-ps5
export PKG_CONFIG_PATH := $(CURDIR)/.deps/host/lib/pkgconfig:$(CURDIR)/.deps/host/lib64/pkgconfig:$(PKG_CONFIG_PATH)
CA ?= /etc/ssl/certs/ca-certificates.crt
CPPFLAGS := -Isrc -Ibuild/generated -DSB_VERSION='"$(VERSION)"' -D_DEFAULT_SOURCE
CFLAGS := -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Werror -pthread
HOST_PKGS := json-c sqlite3 openssl libcurl libarchive libxml-2.0 libsmb2
HOST_FLAGS = $(subst -I,-isystem ,$(shell pkg-config --cflags $(HOST_PKGS)))
HOST_LIBS = $(shell pkg-config --libs $(HOST_PKGS)) -lz -lcrypto
SOURCES := $(shell find src -name '*.c' ! -name main.c)
ASSETS := build/generated/assets.c
WEB := $(shell find web -type f)
.PHONY: all build test network-test sanitize ps5 clean ui-preview
all: build
build: build/ps5-save-backup
$(ASSETS): $(WEB) scripts/embed.py $(CA)
	python3 scripts/embed.py $(CA)
build/ps5-save-backup: src/main.c $(SOURCES) src/sb.h $(ASSETS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(HOST_FLAGS) src/main.c $(SOURCES) $(ASSETS) -o $@ $(HOST_LIBS)
build/unit: tests/unit/test.c $(SOURCES) src/sb.h $(ASSETS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(HOST_FLAGS) tests/unit/test.c $(SOURCES) $(ASSETS) -o $@ $(HOST_LIBS)
test: build build/unit
	./build/unit
	python3 -m unittest discover -s tests/integration -v
build/ps5-save-backup-test: src/main.c $(SOURCES) src/sb.h $(ASSETS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSB_TESTING $(HOST_FLAGS) src/main.c $(SOURCES) $(ASSETS) -o $@ $(HOST_LIBS)
network-test: build/ps5-save-backup-test
	SB_TEST_BINARY=$(CURDIR)/build/ps5-save-backup-test python3 -m unittest discover -s tests/integration -p test_network.py -v
sanitize: $(ASSETS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -O1 -fno-omit-frame-pointer -fsanitize=address,undefined $(HOST_FLAGS) tests/unit/test.c $(SOURCES) $(ASSETS) -o build/unit-sanitize $(HOST_LIBS)
	ASAN_OPTIONS=detect_leaks=1 ./build/unit-sanitize
PS5_LIBS := -larchive -lxml2 -llzma -lbz2 -lzstd -ljson-c -lsqlite3 -lsmb2 -lcurl -lpsl -lssl -lcrypto -lz -liconv -lpthread
ps5: $(ASSETS)
	$(SDK)/bin/prospero-clang $(CPPFLAGS) $(CFLAGS) -DSB_PS5 -isystem $(PARSERS)/include -isystem $(PARSERS)/include/libxml2 -isystem $(PREFIX)/include -isystem $(PREFIX)/include/libxml2 -L$(PARSERS)/lib -L$(PREFIX)/lib src/main.c $(SOURCES) $(ASSETS) -o build/ps5-save-backup.elf $(PS5_LIBS)
	python3 scripts/check_elf.py build/ps5-save-backup.elf
ui-preview: build
	./build/ps5-save-backup --state /tmp/ps5-savebackup-preview --bind 127.0.0.1
clean:
	rm -rf build
