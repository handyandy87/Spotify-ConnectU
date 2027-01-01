# Spotify ConnectU on the Biscotti engine in BISCOTTI, a Wii U app that is a Connect receiver. The
# build rules are the web app template's, in $(WIIU)/mk/webapp.mk, with app.cmake and content.cmake
# here:
#   make                the engine with the baseline JIT and the DFG in, then SpotifyConnectU.wuhb
#   make app            the wuhb alone, against the engine as it stands
#   make JSC_DFG=0 JSC_JIT=1  the baseline JIT only, in build-jit/
#   make JSC_DFG=0      neither JIT, in build-nojit/
#   make connect-test   the Mac tests (the shared core compiles once; -j runs the compiles side by
#                       side): state machine, config, storage, fake driver, bridge JSON, fakes,
#                       pairing, the access point session against a fake one, login5, the dealer and
#                       the Connect device against fake ones, the GamePad page's routing and shared
#                       driver; make test is the same
#   make web-test       the fake bridge's own checks; needs node
#   make page-test      the page in a headless WebKit against the fake bridge; needs node and PLAYWRIGHT_DIR
#   make branding-test  the committed Menu icon and boot images against the generator; needs python3 with Pillow
#   make syntax         the console files through devkitPPC's compiler, -fsyntax-only
#   make page-check     see webapp.mk
# connect-test, web-test, page-test and branding-test need no engine and no toolchain.

TARGET	:=	SpotifyConnectU
# The name on the Wii U Menu. src/AppName.h carries the same name and title, and the page test
# compares them.
TITLE	:=	Spotify ConnectU
AUTHOR	:=	handyandy87
FFMPEG_SET	:=	web

# The engine release the app builds against. A published copy of the app carries it as a git
# submodule in biscotti/ at this tag.
BISCOTTI_URL	:=	https://github.com/handyandy87/Biscotti.git
BISCOTTI_TAG	:=	v0.2.4

# The public repo scripts/export writes the app to.
REPO	:=	Spotify-ConnectU

# What the build and the tests read past the fixed set, so a published copy builds the same app.
EXPORT_FILES	:=	DESIGN.md docs syntax.sh assets branding test vendor

# WIIU is the folder that holds mk/, and BISCOTTI the engine's.
TOPDIR	?=	$(CURDIR)
WIIU	:=	$(TOPDIR)
BISCOTTI	:=	$(TOPDIR)/biscotti

BRIDGE := $(BISCOTTI)/port/Source/WebKitLegacy/wiiu
CXXFLAGS_MAC := -std=c++17 -O1 -Wall -Wextra -pthread -Isrc -Itest -I$(BRIDGE) -I$(BISCOTTI)/present
# The pieces the tests share, which are the app's own code without its console half.
CORE := src/Config.cpp src/State.cpp src/FileStorage.cpp src/FakeDriver.cpp \
	src/Sha1.cpp src/Aes.cpp src/Base64.cpp src/DiffieHellman.cpp src/PairingBlob.cpp \
	src/Dns.cpp src/MdnsResponder.cpp src/HttpServer.cpp src/ZeroconfHandler.cpp src/Pairing.cpp src/console/ConsoleNet.cpp \
	src/Protobuf.cpp src/Rsa.cpp src/Shannon.cpp src/ApResolve.cpp src/ApProtocol.cpp src/ApSession.cpp src/CredentialStore.cpp \
	src/Json.cpp src/Gzip.cpp src/Login5.cpp src/DeviceCode.cpp src/WebSocket.cpp src/Dealer.cpp src/ConnectProto.cpp src/Spclient.cpp src/ServerClock.cpp \
	src/CatalogProto.cpp src/Catalog.cpp src/Lyrics.cpp src/Video.cpp src/Shape.cpp \
	src/ConnectDevice.cpp src/SessionDriver.cpp \
	src/TrackFiles.cpp src/AudioKey.cpp src/AudioDecrypt.cpp src/OggPages.cpp src/VorbisStream.cpp src/AudioPlayer.cpp src/AudioTrace.cpp
TESTS := video-test shape-test state-test config-test storage-test driver-test crypto-test mdns-test pairing-test ap-test session-test \
	login5-test devicecode-test dealer-test device-test player-test catalog-test lyrics-test console-http-test dns-timeout-test screens-test server-clock-test

.PHONY: test connect-test web-test page-test branding-test syntax

# The tests need no toolchain, so they run where DEVKITPRO isn't set.
ifneq ($(filter-out test connect-test web-test page-test branding-test syntax build/test/%,$(or $(MAKECMDGOALS),all)),)
include $(WIIU)/mk/webapp.mk
endif

test: connect-test

COREOBJ := $(patsubst src/%.cpp,build/test/obj/%.o,$(CORE))
.SECONDARY: $(COREOBJ)
HEADERS := $(wildcard src/*.h src/fake/*.h src/console/ConsoleNet.h test/*.h test/vectors/*) \
	$(BISCOTTI)/port/Source/WebCore/platform/wiiu/SocketSetupWiiU.h $(BRIDGE)/ConnectModel.h $(BRIDGE)/ReplacementFiles.h $(BISCOTTI)/present/Idle.h $(BISCOTTI)/present/CardFile.h

connect-test: $(addprefix build/test/,$(TESTS))
	@set -e; for t in $(TESTS); do echo "== $$t"; build/test/$$t; done

# The core is compiled once into objects, and each test links them. Run make with -j to compile
# the objects side by side.
build/test/obj/%.o: src/%.cpp $(HEADERS)
	@mkdir -p $(dir $@)
	c++ $(CXXFLAGS_MAC) -c -o $@ $<

build/test/%: test/%.cpp $(COREOBJ) $(HEADERS)
	@mkdir -p build/test
	c++ $(CXXFLAGS_MAC) -o $@ $< $(COREOBJ) -lz

# ConsoleHttpClient is the console's half, so this one links it and nothing else of the core.
build/test/console-http-test: test/console-http-test.cpp src/console/ConsoleHttp.cpp src/console/ConsoleHttp.h src/HttpClient.h $(HEADERS)
	@mkdir -p build/test
	c++ $(CXXFLAGS_MAC) -o $@ test/console-http-test.cpp src/console/ConsoleHttp.cpp -lcurl

NODE ?= node

web-test:
	$(NODE) test/web/bridge.test.js

# PLAYWRIGHT_DIR holds node_modules/playwright-core with its WebKit build; test/web/run.sh says how.
page-test:
	sh test/web/run.sh

branding-test:
	python3 branding/make_branding.py --check

# The console's half, checked without linking it: the headers and each source against wut and
# devkitPPC. Nothing here runs.
syntax:
	BISCOTTI=$(BISCOTTI) sh syntax.sh
