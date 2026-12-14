# Build with MinGW-w64 and GNU make: on Linux (cross-compiling) or on Windows
# in an MSYS2 MINGW64 shell (make CXX=g++ WINDRES=windres). For Microsoft C++
# Build Tools use Makefile.msvc instead. See docs/building.md.
#
#   make            client exe + server binary
#   make check      server tests + client unit tests (under wine)
#   make e2e        client <-> server round trip (under wine)

CXX     = x86_64-w64-mingw32-g++
WINDRES = x86_64-w64-mingw32-windres
GO     ?= $(shell command -v go || echo /usr/local/go/bin/go)
WINE   ?= wine
export WINEPREFIX ?= $(abspath $(BUILD))/wineprefix
export WINEDEBUG ?= -all
BUILD   = build
OBJ     = $(BUILD)/obj

CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -municode -DUNICODE -D_UNICODE \
           -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -MMD -MP
LDFLAGS  = -static -municode -s
LIBS     = -lbcrypt -lcrypt32 -lwininet -lole32 -loleaut32 -luuid -lwindowscodecs \
           -lshell32 -lcomctl32 -luser32 -lgdi32

CORE  = util log crypto payload compress formats image clipboard files net config hotkey
APP   = $(CORE) paste settings main
TESTS = $(CORE)

APP_OBJS  = $(APP:%=$(OBJ)/%.o) $(OBJ)/app.res.o
TEST_OBJS = $(TESTS:%=$(OBJ)/%.o) $(OBJ)/test_main.o

.PHONY: all client server tests check e2e clean version version-check dist

all: client server

client: $(BUILD)/net-clipboard.exe
server: $(BUILD)/net-clipboard-server
tests: $(BUILD)/tests.exe

$(BUILD)/net-clipboard.exe: $(APP_OBJS)
	$(CXX) -mwindows $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/tests.exe: $(TEST_OBJS)
	$(CXX) -mconsole $(LDFLAGS) -o $@ $^ $(LIBS)

$(OBJ)/%.o: client/src/%.cpp | $(OBJ)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(OBJ)/test_main.o: client/tests/test_main.cpp | $(OBJ)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(OBJ)/app.res.o: client/res/app.rc client/res/resource.h client/res/version.h client/res/app.manifest \
                  $(wildcard client/res/*.ico) | $(OBJ)
	$(WINDRES) -I client/res -O coff -o $@ $<

$(BUILD)/net-clipboard-server: $(wildcard server/*.go) server/go.mod
	cd server && CGO_ENABLED=0 $(GO) build -trimpath -ldflags=-s -o ../$@ .

$(OBJ):
	mkdir -p $@

check: tests version-check
	cd server && $(GO) vet ./... && $(GO) test ./...
	$(WINE) $(BUILD)/tests.exe

E2E_PORT ?= 18080
E2E_INTERCEPT_PORT ?= 18081
e2e: tests server
	@$(BUILD)/net-clipboard-server -http 127.0.0.1:$(E2E_PORT) 2>$(BUILD)/e2e-server.log & pid=$$!; \
	python3 -I client/tests/intercept_server.py $(E2E_INTERCEPT_PORT) 2>>$(BUILD)/e2e-server.log & ipid=$$!; \
	sleep 0.5; \
	rm -f $(BUILD)/e2e-client.log; \
	$(WINE) $(BUILD)/tests.exe --e2e 127.0.0.1:$(E2E_PORT) 'build\e2e-client.log' \
		127.0.0.1:$(E2E_INTERCEPT_PORT); rc=$$?; \
	kill $$pid $$ipid; echo "server log:"; cat $(BUILD)/e2e-server.log; \
	echo "client log: $(BUILD)/e2e-client.log"; exit $$rc

# The version is defined in client/res/version.h; server/main.go must agree.
VERSION := $(shell sed -n 's/^\#define NC_VERSION "\(.*\)"$$/\1/p' client/res/version.h)
version:
	@echo $(VERSION)
version-check:
	@v="$(VERSION)"; set -e; \
	[ -n "$$v" ] || { echo "version-check: NC_VERSION not found in client/res/version.h"; exit 1; }; \
	nums=$$(sed -n 's/^\#define NC_VERSION_\(MAJOR\|MINOR\|PATCH\) \([0-9]*\)$$/\2/p' client/res/version.h | paste -sd.); \
	[ "$$nums" = "$$v" ] || { echo "version-check: NC_VERSION_MAJOR/MINOR/PATCH ($$nums) != NC_VERSION ($$v)"; exit 1; }; \
	grep -q "^const version = \"$$v\"$$" server/main.go || \
		{ echo "version-check: server/main.go does not have version $$v"; exit 1; }; \
	echo "version $$v"

# Release files in $(BUILD)/dist: the client exe, static Linux servers for
# amd64 and arm64, and SHA256SUMS. Used by .github/workflows/release.yml.
DIST = $(BUILD)/dist
dist: client version-check
	rm -rf $(DIST) && mkdir -p $(DIST)
	cp $(BUILD)/net-clipboard.exe $(DIST)/
	for arch in amd64 arm64; do \
		(cd server && CGO_ENABLED=0 GOOS=linux GOARCH=$$arch $(GO) build -trimpath -ldflags=-s \
			-o ../$(DIST)/net-clipboard-server-linux-$$arch .) || exit 1; \
	done
	cd $(DIST) && sha256sum * > SHA256SUMS && cat SHA256SUMS

clean:
	rm -rf $(BUILD)

-include $(wildcard $(OBJ)/*.d)
