#!/usr/bin/env bash
# Offline checks for login, device id, lyrics, clipping and covers. Builds with
# the host compiler in a temp dir, no vitasdk, no network.
#   bash tests/run.sh
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cxx=${CXX:-g++}
cc=${CC:-gcc}
flags=(-std=c++20 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -Iinclude -Ithird_party/cJSON)

"$cc" -c -O1 -g -fsanitize=address,undefined third_party/cJSON/cJSON.c -o "$out/cJSON.o"

# name, then what it links with.
check() {
    local name=$1
    shift
    "$cxx" "${flags[@]}" "tests/$name.cpp" "$@" -o "$out/$name" && "$out/$name"
}

jobs=()
check pairing_test src/Pairing.cpp "$out/cJSON.o" & jobs+=($!)
check device_id_test src/DeviceId.cpp & jobs+=($!)
check lyrics_test src/Lyrics.cpp "$out/cJSON.o" & jobs+=($!)
check draw_clip_test src/DrawClip.cpp & jobs+=($!)
check picture_test src/Picture.cpp & jobs+=($!)
check mosaic_test & jobs+=($!)
check song_files_test -Ipatch src/Catalog.cpp src/Proto.cpp "$out/cJSON.o" & jobs+=($!)
check remote_presses_test & jobs+=($!)
check input_latch_test & jobs+=($!)
check touch_motion_test & jobs+=($!)
check rear_touch_test & jobs+=($!)
check dealer_pulse_test & jobs+=($!)
check dealer_hosts_test src/DealerHosts.cpp "$out/cJSON.o" & jobs+=($!)
check screen_off_test & jobs+=($!)
check play_queue_test & jobs+=($!)
check equalizer_test & jobs+=($!)
check likes_test & jobs+=($!)
check recent_test src/Catalog.cpp src/Proto.cpp -Ipatch "$out/cJSON.o" & jobs+=($!)
check headphones_test & jobs+=($!)
check release_test src/Release.cpp & jobs+=($!)
check utf16_test & jobs+=($!)
check mdns_test -Ipatch & jobs+=($!)
check http_retry_test & jobs+=($!)
check log_test src/Log.cpp & jobs+=($!)
check http_server_test support/HttpServer.cpp -Isupport -isystem tests/playback/stubs -pthread & jobs+=($!)
check config_test patch/ConfigJSON.cpp support/JSONObject.cpp "$out/cJSON.o" -Ipatch -Iinclude -isystem tests/playback/track \
    -isystem tests/playback/stubs -isystem cspot/cspot/include -isystem support & jobs+=($!)
check cli_file_test src/CliFile.cpp -Icspot/cspot/include -Wl,--wrap=rename -pthread & jobs+=($!)
# Our replacements first, the rest of the decoder from the submodule. The limits are close to the
# console's; VORBIS_SERIES picks other damage, the same on every machine.
vorbis() {
    local tremor=third_party/tremor sources=(patch/tremor/*.c) file
    for file in "$tremor"/*.c; do
        [[ $file == *example* || $file == *framing* || -e patch/tremor/${file##*/} ]] || sources+=("$file")
    done
    "$cc" -g -O2 -w -fsanitize=address,undefined -fno-sanitize-recover=all -fno-sanitize=shift,signed-integer-overflow \
        -Ipatch/tremor -I"$tremor" tests/vorbis_test.c "${sources[@]}" -lm -Wl,--wrap=malloc,--wrap=calloc -o "$out/vorbis_test"
    export ASAN_OPTIONS=allocator_may_return_null=1:max_allocation_size_mb=16
    ulimit -s 256
    local series runs=() bad=0
    for series in ${VORBIS_SERIES:-0 1 2 3 4 5 6 7}; do
        VORBIS_SERIES=$series timeout 120 "$out/vorbis_test" tests/vorbis.ogg 0x685a603e > "$out/vorbis$series.log" 2>&1 &
        runs+=("$!:$series")
    done
    for series in "${runs[@]}"; do
        wait "${series%%:*}" && continue
        bad=1
        echo "vorbis_test, VORBIS_SERIES=${series#*:}:"
        tr '\r' '\n' < "$out/vorbis${series#*:}.log" | grep -a -v '^damage' | head -30
    done
    [[ $bad == 0 ]] && echo "vorbis_test ok"
}
vorbis & jobs+=($!)
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
python3 tests/check_tls.py || failed=1
exit $failed
