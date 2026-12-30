#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# Not --recursive: cspot's own submodule, the library bell, has no licence and is
# not used (patch/README.md).
git submodule update --init
