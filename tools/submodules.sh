#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# The same pinned Tremor object is available even when Xiph's GitLab is down.
git submodule update --init cspot
git -C cspot submodule update --init cspot/bell
git -C cspot/cspot/bell -c submodule.tremor.url=https://github.com/anszom/jl-tremor.git \
    submodule update --init cJSON nanopb tremor
