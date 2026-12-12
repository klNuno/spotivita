#!/usr/bin/env bash
# Offline checks for the audio path (ring, output queue, playback rules).
# Host compiler only, no vitasdk, no network, no Spotify account. Each test
# runs once under ASan and UBSan, then once under TSan for the threads.
#   bash tests/playback/run.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cxx=${CXX:-g++}
flags=(-std=c++17 -Wall -Wextra -Werror -g -O1 -pthread -Iinclude -Ipatch)

build_and_run() {
    local name=$1; shift
    "$cxx" "${flags[@]}" -fsanitize=address,undefined "$@" -o "$out/$name"
    "$out/$name"
    "$cxx" "${flags[@]}" -fsanitize=thread "$@" -o "$out/$name.tsan"
    "$out/$name.tsan"
}

build_and_run audio_queue_test tests/playback/audio_queue_test.cpp src/CircularBuffer.cpp
build_and_run playback_rules_test tests/playback/playback_rules_test.cpp
