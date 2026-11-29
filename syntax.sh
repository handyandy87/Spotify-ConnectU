# The console's half of the app through devkitPPC's compiler with -fsyntax-only: every source and
# header that includes wut, the engine's seam or the engine's media layer. Nothing is linked and
# nothing runs, and the engine needn't be built.
# usage: sh syntax.sh   (DEVKITPRO defaults to /opt/devkitpro, BISCOTTI to ../../webkit, DEPS_PREFIX to the engine's deps-wiiu for curl)
set -e
cd "$(dirname "$0")"
DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
CXX="$DEVKITPRO/devkitPPC/bin/powerpc-eabi-g++"
ENGINE=${BISCOTTI:-../../webkit}
PORT=$ENGINE/port/Source/WebKitLegacy/wiiu
DEPS=${DEPS_PREFIX:-$ENGINE/build/deps-wiiu}
FLAGS="-std=gnu++20 -mcpu=750 -meabi -mhard-float -ffunction-sections -fdata-sections -O0 -Wall -Wextra -Werror \
 -D__WIIU__ -D__WUT__ -DAPP_NAME=\"SpotifyConnectU\" -DAPP_FOLDER=\"spotifyconnectu\" \
 -isystem $DEVKITPRO/wut/include -isystem $DEVKITPRO/portlibs/ppc/include -isystem $DEVKITPRO/portlibs/wiiu/include \
 -isystem $DEPS/include -Isrc -I$PORT -I$ENGINE/present -I$ENGINE/media -I$ENGINE/deps/compat"
[ -x "$CXX" ] || { echo "no $CXX"; exit 1; }
failed=0
# The console probes aren't exported, so a copy without them checks the app alone.
probes=
for probe in pairingtest aptest dealertest playertest; do
    [ ! -d "$probe" ] || probes="$probes $probe/main.cpp"
done
for file in src/main.cpp src/EngineThread.cpp src/Log.cpp src/FileStorage.cpp src/Config.cpp src/State.cpp src/FakeDriver.cpp \
    src/console/ConsoleClock.cpp src/console/ConsoleRandom.cpp src/console/ConsoleNet.cpp src/console/ConsoleHttp.cpp \
    src/console/ConsoleExecutor.cpp src/console/ConsoleAudioSink.h \
    src/Sha1.cpp src/Aes.cpp src/Base64.cpp src/DiffieHellman.cpp src/PairingBlob.cpp src/Dns.cpp src/MdnsResponder.cpp \
    src/HttpServer.cpp src/ZeroconfHandler.cpp src/Pairing.cpp src/Protobuf.cpp src/Rsa.cpp src/Shannon.cpp src/ApResolve.cpp \
    src/ApProtocol.cpp src/ApSession.cpp src/CredentialStore.cpp src/SessionDriver.cpp src/Json.cpp src/Gzip.cpp src/Login5.cpp src/DeviceCode.cpp \
    src/WebSocket.cpp src/Dealer.cpp src/ConnectProto.cpp src/CatalogProto.cpp src/Catalog.cpp src/Lyrics.cpp src/Video.cpp src/Shape.cpp src/Spclient.cpp src/ServerClock.cpp src/ConnectDevice.cpp src/console/ConsoleTls.cpp \
    src/TrackFiles.cpp src/AudioKey.cpp src/AudioDecrypt.cpp src/OggPages.cpp src/VorbisStream.cpp src/AudioPlayer.cpp src/AudioTrace.cpp \
    $probes; do
    case $file in
    *ConsoleAudioSink.h)
        # A header-only class: a one-line file that includes it.
        tmp=$(mktemp -d "${TMPDIR:-/tmp}/connect-syntax.XXXXXX")
        src=$tmp/sink.cpp
        echo '#include "console/ConsoleAudioSink.h"' > "$src"
        ;;
    *) src=$file ;;
    esac
    # OpenSSL's headers only come with the engine's deps build.
    if [ ! -d "$DEPS/include/openssl" ] && grep -q '#include <openssl/' "$src"; then
        echo "skip $file (no OpenSSL headers in $DEPS)"
        continue
    fi
    if "$CXX" $FLAGS -fsyntax-only "$src" 2>"${TMPDIR:-/tmp}/connect-syntax.err"; then
        echo "ok   $file"
    else
        echo "FAIL $file"
        head -20 "${TMPDIR:-/tmp}/connect-syntax.err"
        failed=1
    fi
    [ "$src" = "$file" ] || rm -rf "$tmp"
done
exit $failed
