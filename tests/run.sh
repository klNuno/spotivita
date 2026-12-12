#!/usr/bin/env bash
# Offline checks for login, device id and lyrics. Builds with the
# host compiler in a temp dir, no vitasdk, no network.
#   bash tests/run.sh
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cxx=${CXX:-g++}
cc=${CC:-gcc}
flags=(-std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Iinclude -Icspot/cspot/bell/cJSON)

"$cc" -c -O1 -g -fsanitize=address,undefined cspot/cspot/bell/cJSON/cJSON.c -o "$out/cJSON.o"
"$cxx" "${flags[@]}" tests/pairing_test.cpp src/Pairing.cpp "$out/cJSON.o" -o "$out/pairing_test"
"$cxx" "${flags[@]}" tests/device_id_test.cpp src/DeviceId.cpp -o "$out/device_id_test"

"$out/pairing_test"
"$out/device_id_test"
"$cxx" "${flags[@]}" tests/lyrics_test.cpp src/Lyrics.cpp "$out/cJSON.o" -o "$out/lyrics_test"
"$out/lyrics_test"
python3 tests/check_tls.py
