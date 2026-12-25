# Build with MinGW-w64 and GNU make: on Linux (cross-compiling) or on Windows
# in an MSYS2 MINGW64 shell (make CXX=g++ WINDRES=windres). For Microsoft C++
# Build Tools use Makefile.msvc instead. See docs/building.md.
#
#   make            Windows and native Linux clients + server
#   make check      server and client unit tests (Windows under wine)
#   make e2e        native and Wine interoperability tests

CXX     = x86_64-w64-mingw32-g++
WINDRES = x86_64-w64-mingw32-windres
GO     ?= $(shell command -v go || echo /usr/local/go/bin/go)
WINE   ?= wine
export WINEPREFIX ?= $(abspath $(BUILD))/wineprefix
export WINEDEBUG ?= -all
BUILD   = build
OBJ     = $(BUILD)/windows
LIN     = $(BUILD)/linux
CC_WIN  ?= $(subst g++,gcc,$(CXX))
CXX_LINUX ?= g++
PKG_CONFIG ?= pkg-config
PACKAGES = libcurl libcrypto libzstd
COMMON = util info blob payload compress text clipboard_formats transfer
FLAGS = -std=c++17 -O2 -Wall -Wextra -MMD -MP -Iclient/common
WINFLAGS = $(FLAGS) -Iclient/windows -Ithird_party/zstd -municode -DUNICODE -D_UNICODE \
           -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
LINFLAGS = $(FLAGS) $(SANITIZE) -Iclient/linux $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
LDFLAGS  = -static -municode -s
LIBS     = -lbcrypt -lcrypt32 -lwininet -lole32 -loleaut32 -luuid -lwindowscodecs \
           -lshell32 -lcomctl32 -luser32 -lgdi32

CORE = $(COMMON) util_win log crypto image clipboard files net config hotkey zstd jobs
APP   = $(CORE) paste settings main
TESTS = $(CORE)

APP_OBJS  = $(APP:%=$(OBJ)/%.o) $(OBJ)/app.res.o
TEST_OBJS = $(TESTS:%=$(OBJ)/%.o) $(OBJ)/test_windows.o

.PHONY: all client server tests check check-cli check-sanitize check-deps cli e2e e2e-cli clean version version-check dist

all: client server cli

client: $(BUILD)/net-clipboard.exe
server: $(BUILD)/net-clipboard-server
tests: $(BUILD)/tests.exe

$(BUILD)/net-clipboard.exe: $(APP_OBJS)
	$(CXX) -mwindows $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/tests.exe: $(TEST_OBJS)
	$(CXX) -mconsole $(LDFLAGS) -o $@ $^ $(LIBS)

vpath %.cpp client/common client/windows client/tests
$(OBJ)/%.o: %.cpp | $(OBJ)
	$(CXX) $(WINFLAGS) -c -o $@ $<

$(OBJ)/zstd.o: third_party/zstd/zstd.c third_party/zstd/zstd.h third_party/zstd/zstd_errors.h | $(OBJ)
	$(CC_WIN) -O2 -c -o $@ $<

RES = client/windows/res
$(OBJ)/app.res.o: $(RES)/app.rc $(RES)/resource.h client/common/version.h $(RES)/app.manifest \
                  $(wildcard $(RES)/*.ico) THIRD-PARTY-NOTICES.txt LICENSE | $(OBJ)
	$(WINDRES) -I $(RES) -I client/common -I . -O coff -o $@ $<

LINCORE = $(COMMON) crypto files config net output
LINOBJS = $(LINCORE:%=$(LIN)/%.o)
cli: $(BUILD)/net-clipboard

check-deps:
	@$(PKG_CONFIG) --print-errors --exists $(PACKAGES) || { echo "Install development packages for $(PACKAGES) and pkg-config" >&2; exit 1; }

$(LIN)/%.o: client/linux/%.cpp | $(LIN) check-deps
	$(CXX_LINUX) $(LINFLAGS) -c -o $@ $<

$(LIN)/%.o: client/common/%.cpp | $(LIN) check-deps
	$(CXX_LINUX) $(LINFLAGS) -c -o $@ $<

$(LIN)/test_linux.o: client/tests/test_linux.cpp | $(LIN) check-deps
	$(CXX_LINUX) $(LINFLAGS) -c -o $@ $<

$(BUILD)/net-clipboard: $(LINOBJS) $(LIN)/main.o
	$(CXX_LINUX) $(SANITIZE) -o $@ $^ $(shell $(PKG_CONFIG) --libs $(PACKAGES))

$(LIN)/tests: $(LINOBJS) $(LIN)/test_linux.o
	$(CXX_LINUX) $(SANITIZE) -o $@ $^ $(shell $(PKG_CONFIG) --libs $(PACKAGES))

check-cli: cli $(LIN)/tests
	$(LIN)/tests

# Keep instrumented objects and binaries out of normal builds and releases.
check-sanitize:
	$(MAKE) BUILD=$(BUILD)/sanitize \
		SANITIZE="-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all" \
		check-cli e2e-cli

$(BUILD)/net-clipboard-server: $(wildcard server/*.go) server/go.mod
	mkdir -p $(BUILD)
	cd server && CGO_ENABLED=0 $(GO) build -trimpath -ldflags=-s -o ../$@ .

$(OBJ) $(LIN):
	mkdir -p $@

check: tests version-check check-cli
	cd server && $(GO) vet ./... && $(GO) test ./...
	$(WINE) $(BUILD)/tests.exe

E2E_PORT ?= 18080
E2E_INTERCEPT_PORT ?= 18081
e2e: tests server cli
	BUILD_DIR="$(BUILD)" python3 -I client/tests/e2e.py $(E2E_PORT) $(E2E_INTERCEPT_PORT) $(WINE)

e2e-cli: server cli
	BUILD_DIR="$(BUILD)" python3 -I client/tests/e2e.py $(E2E_PORT) $(E2E_INTERCEPT_PORT)

# The version is defined in client/common/version.h; server/main.go must agree.
VERSION := $(shell sed -n 's/^\#define NC_VERSION "\(.*\)"$$/\1/p' client/common/version.h)
version:
	@echo $(VERSION)
version-check:
	@v="$(VERSION)"; set -e; \
	[ -n "$$v" ] || { echo "version-check: NC_VERSION not found in client/common/version.h"; exit 1; }; \
	nums=$$(sed -n 's/^\#define NC_VERSION_\(MAJOR\|MINOR\|PATCH\) \([0-9]*\)$$/\2/p' client/common/version.h | paste -sd.); \
	[ "$$nums" = "$$v" ] || { echo "version-check: NC_VERSION_MAJOR/MINOR/PATCH ($$nums) != NC_VERSION ($$v)"; exit 1; }; \
	grep -q "^const version = \"$$v\"$$" server/main.go || \
		{ echo "version-check: server/main.go does not have version $$v"; exit 1; }; \
	echo "version $$v"

# Local dist includes the native CLI. Release CI supplies both tested CLIs.
DIST = $(BUILD)/dist
ifeq ($(CLIENT_DIR),)
dist: cli
endif
dist: client version-check
	rm -rf $(DIST) && mkdir -p $(DIST)
	cp $(BUILD)/net-clipboard.exe LICENSE THIRD-PARTY-NOTICES.txt $(DIST)/
ifeq ($(CLIENT_DIR),)
	arch=$$($(GO) env GOHOSTARCH); strip -o $(DIST)/net-clipboard-linux-$$arch $(BUILD)/net-clipboard
else
	for arch in amd64 arm64; do \
		install -m755 $(CLIENT_DIR)/net-clipboard-linux-$$arch $(DIST)/ || exit 1; \
	done
endif
	for arch in amd64 arm64; do \
		(cd server && CGO_ENABLED=0 GOOS=linux GOARCH=$$arch $(GO) build -trimpath -ldflags=-s \
			-o ../$(DIST)/net-clipboard-server-linux-$$arch .) || exit 1; \
	done
	cd $(DIST) && sha256sum * > SHA256SUMS && cat SHA256SUMS

clean:
	rm -rf $(BUILD)

-include $(wildcard $(OBJ)/*.d $(LIN)/*.d)
