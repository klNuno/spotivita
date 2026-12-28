#!/usr/bin/env bash
# Offline checks for the audio path (ring, output queue, playback rules, chunk
# downloads, position on screen). Host compiler only, no vitasdk, no network, no Spotify account.
# Each test runs once under ASan and UBSan, then once under TSan for the
# threads; the runs are independent and go side by side.
#   bash tests/playback/run.sh [test name]
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cxx="${CXX:-g++} -std=c++17"
only=${1:-}
jobs=()
objects=()

# A test that hangs is a failure, not a stuck build.
one() {
    local name=$1 sanitizer=$2; shift 2
    $cxx -g -O1 -pthread "-fsanitize=$sanitizer" "$@" -o "$out/$name.$sanitizer" &&
        timeout "${TEST_TIMEOUT:-60}" "$out/$name.$sanitizer"
}

build_and_run() {
    local name=$1; shift
    if [[ -n "$only" && "$only" != "$name" ]]; then return; fi
    for sanitizer in address,undefined thread; do
        one "$name" "$sanitizer" "$@" > "$out/$name.$sanitizer.log" 2>&1 &
        jobs+=("$! $name.$sanitizer")
    done
}

strict=(-Wall -Wextra -Werror -Iinclude -Ipatch)
build_and_run audio_queue_test "${strict[@]}" tests/playback/audio_queue_test.cpp src/CircularBuffer.cpp
# Its own folder first: a console whose audio port fails.
build_and_run audio_sink_test -Itests/playback/sink "${strict[@]}" -Itests/playback/stubs -isystem cspot/cspot/bell/include \
    tests/playback/audio_sink_test.cpp src/VitaAudioSink.cpp src/CircularBuffer.cpp
build_and_run playback_rules_test "${strict[@]}" tests/playback/playback_rules_test.cpp
build_and_run connect_test "${strict[@]}" tests/playback/connect_test.cpp
build_and_run player_model_test "${strict[@]}" -Itests/playback/stubs tests/playback/player_model_test.cpp

# The patches that replace cspot files, next to stand-ins for the access point,
# the crypto and the Vita queue: a copy, since they include each other by name.
src="$out/cspot"
mkdir -p "$src/platform"
cp patch/AudioChunk.* patch/AudioChunkManager.* patch/ChunkedByteStream.* patch/PlayerSupport.h patch/bell/Task.h \
   patch/bell/WrappedSemaphore.cpp cspot/cspot/include/Utils.h cspot/cspot/src/Utils.cpp \
   cspot/cspot/bell/include/ByteStream.h tests/playback/stubs/*.h "$src/"
cp cspot/cspot/bell/include/platform/WrappedSemaphore.h "$src/platform/"
build_and_run chunk_stream_test -I"$src" -include cstdint -include cstring tests/playback/chunk_stream_test.cpp \
    "$src"/AudioChunk.cpp "$src"/AudioChunkManager.cpp "$src"/ChunkedByteStream.cpp \
    "$src"/WrappedSemaphore.cpp "$src"/Utils.cpp

build_and_run task_test -Ipatch/bell -Wl,--wrap=pthread_attr_init,--wrap=pthread_create \
    tests/playback/task_test.cpp

# The same way, the real MercuryManager on a link the test cuts.
link="$out/link"
mkdir -p "$link/platform"
cp "$src"/{AudioChunk,AudioChunkManager,Utils}.* "$src"/{Task,ByteStream,BellLogger,Crypto,Logger,Queue}.h \
   "$src/WrappedSemaphore.cpp" patch/MercuryManager.* patch/MercuryManagerSupport.h patch/PlayerSupport.h \
   cspot/cspot/include/Packet.h cspot/cspot/src/Packet.cpp "$link/"
cp "$src/platform/WrappedSemaphore.h" "$link/platform/"
cp -r tests/playback/link/* "$link/"
timeouts=(-DPING_TIMEOUT_MS=Server::pingLimitMs -DAUDIOCHUNK_TIMEOUT_MS=1000 -DLINK_SILENCE_MS=3000 -DRECONNECTION_RETRY_MS=50 -DAUDIO_KEY_TIMEOUT_MS=300)
build_and_run link_test "${timeouts[@]}" -I"$link" -include cstdint -include cstring tests/playback/link_test.cpp "$link"/*.cpp

# And the real SpircController, between a player and a link that the test holds.
spirc="$out/spirc"
mkdir -p "$spirc"
cp patch/SpircController.* patch/PlayerSupport.h patch/SongFiles.h cspot/cspot/{include,src}/{PlayerState,TrackReference,Utils}.* \
   cspot/cspot/include/{ConstantParameters,CspotAssert}.h "$spirc/"
cp -r tests/playback/spirc/* "$spirc/"
build_and_run spirc_test -I"$spirc" -include cstdint -include cstring tests/playback/spirc_test.cpp "$spirc"/*.cpp

# The real Player and SpotifyTrack, between that link and a decoder.
track="$out/track"
mkdir -p "$track/platform"
cp patch/Player.* patch/SpotifyTrack.* patch/PlayerSupport.h patch/SongFiles.h patch/bell/{Task.h,WrappedSemaphore.cpp} \
   tests/playback/stubs/{Logger,Crypto}.h cspot/cspot/{include,src}/Utils.* cspot/cspot/include/ConstantParameters.h \
   cspot/cspot/bell/include/AudioSink.h "$track/"
cp -r cspot/cspot/bell/include/platform "$track/"
cp -r tests/playback/track/* "$track/"
build_and_run track_test -I"$track" -include cstdint -include cstring tests/playback/track_test.cpp "$track"/*.cpp

# What a phone posts to sign the console in, without its cryptography.
pairing="$out/pairing"
mkdir -p "$pairing"
cp patch/{LoginBlob,ZeroconfAuthenticator}.* patch/bell/Task.h tests/playback/stubs/{Logger,BellLogger}.h \
   cspot/cspot/{include,src}/Utils.* cspot/cspot/include/ConstantParameters.h cspot/cspot/bell/include/{BaseHTTPServer,JSONObject}.h \
   cspot/cspot/bell/src/JSONObject.cpp cspot/cspot/bell/cJSON/cJSON.* "$pairing/"
cp -r tests/playback/pairing/* "$pairing/"
build_and_run phone_login_test -I"$pairing" -include BellLogger.h -include cstdint -include cstring tests/playback/phone_login_test.cpp \
    "$pairing"/*.cpp "$pairing/cJSON.c"

# Which access point is asked, and what its answers say.
login="$out/login"
mkdir -p "$login"
cp patch/{ApResolve,MercuryResponse}.cpp patch/MercuryManagerSupport.h tests/playback/stubs/Logger.h cspot/cspot/{include,src}/Utils.* \
   cspot/cspot/include/{ApResolve,MercuryResponse}.h cspot/cspot/bell/cJSON/cJSON.* "$login/"
cp -r tests/playback/login/* "$login/"
build_and_run login_test -I"$login" -include cstdint -include cstring -include stdexcept -include arpa/inet.h -Wl,--wrap=gethostbyname \
    tests/playback/login_test.cpp "$login"/*.cpp "$login/cJSON.c"

# The connection itself, over a pair of sockets.
wire="$out/wire"
mkdir -p "$wire"
cp patch/{PlainConnection,ShannonConnection,Shannon}.* patch/NetConnect.h tests/playback/stubs/{Logger,Queue}.h \
   cspot/cspot/include/{ShannonConnection,Packet,Utils}.h cspot/cspot/src/{Packet,Utils}.cpp "$wire/"
cp -r cspot/cspot/bell/include/platform "$wire/"
build_and_run wire_test -I"$wire" -include cstdint -include cstring -include arpa/inet.h -Wl,--wrap=send,--wrap=recv \
    tests/playback/wire_test.cpp "$wire"/{PlainConnection,ShannonConnection,Shannon,Packet,Utils}.cpp

# The decoder: Tremor with the files of patch/ over it, in C.
tremor="$out/tremor"
cp -r cspot/cspot/bell/tremor "$tremor"
cp patch/bell/tremor/* "$tremor/"
rm "$tremor/ivorbisfile_example.c"
cxx="${CC:-gcc} -x c -std=gnu11" \
    build_and_run vorbis_test -w -fno-sanitize=shift,signed-integer-overflow -I"$tremor" tests/playback/vorbis_test.c "$tremor"/*.c -x none -lm

# The two together. The decoder is C: compiled apart.
stream="$out/stream"
mkdir -p "$stream"
cp patch/ChunkedAudioStream.* "$src/"
for file in "$tremor"/*.c; do
    ${CC:-gcc} -std=gnu11 -w -g -O1 -fPIC -I"$tremor" -c "$file" -o "$stream/$(basename "$file" .c).o" & objects+=($!)
done
wait "${objects[@]}"
build_and_run stream_test -I"$src" -I"$tremor" -include cstdint -include cstring tests/playback/stream_test.cpp \
    "$src"/{ChunkedAudioStream,AudioChunk,AudioChunkManager,ChunkedByteStream,WrappedSemaphore,Utils}.cpp "$stream"/*.o

failed=0
for job in "${jobs[@]}"; do
    read -r pid name <<< "$job"
    if wait "$pid"; then
        echo "$name: $(tail -n 1 "$out/$name.log")"
    else
        echo "$name FAILED"
        head -n 40 "$out/$name.log"
        failed=1
    fi
done
exit "$failed"
