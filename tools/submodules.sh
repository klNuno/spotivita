#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# The same pinned Tremor object is available even when Xiph's GitLab is down.
git submodule update --init cspot
git -C cspot submodule update --init cspot/bell
bell=cspot/cspot/bell
git -C $bell -c submodule.tremor.url=https://github.com/anszom/jl-tremor.git \
    submodule update --init cJSON nanopb tremor
# Both read what Spotify answers, and the versions bell pins have known memory
# faults: the last releases instead (CMakeLists.txt checks them).
release() {
    git -C "$bell/$1" cat-file -e "$2^{commit}" 2> /dev/null || git -C "$bell/$1" fetch -q --depth 1 origin "$2"
    git -C "$bell/$1" checkout -q "$2"
}
release cJSON c859b25da02955fef659d658b8f324b5cde87be3    # 1.7.19
release nanopb 93550bb52a6216a7396d0a168a42b3a88223d811   # 0.4.9.3
