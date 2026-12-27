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
flags=(-std=c++20 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -Iinclude -Icspot/cspot/bell/cJSON)

"$cc" -c -O1 -g -fsanitize=address,undefined cspot/cspot/bell/cJSON/cJSON.c -o "$out/cJSON.o"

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
check remote_presses_test & jobs+=($!)
check input_latch_test & jobs+=($!)
check utf16_test & jobs+=($!)
check mdns_test -Ipatch & jobs+=($!)
check cli_file_test src/CliFile.cpp -Icspot/cspot/include -Icspot/cspot/bell/include -Wl,--wrap=rename -pthread & jobs+=($!)
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
python3 tests/check_tls.py || failed=1
exit $failed
