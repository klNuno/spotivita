#!/usr/bin/env bash
# Linux x86_64. Needs curl, git, Python 3, uv, tar and xz. No system SDK changes.
set -euo pipefail
cd "$(dirname "$0")/.."
mode=${1:-release}
case "$mode" in
  release) flags=(-DSPOTIVITA_DEVKIT=OFF -DSPOTIVITA_PROBES=OFF) ;;
  dev) flags=(-DSPOTIVITA_DEVKIT=ON -DSPOTIVITA_PROBES=OFF) ;;
  probes) flags=(-DSPOTIVITA_DEVKIT=ON -DSPOTIVITA_PROBES=ON) ;;
  *) echo "usage: $0 [release|dev|probes]" >&2; exit 2 ;;
esac
host="$PWD/build/host"
export VITASDK="$host/vitasdk"
mkdir -p "$host"
sdk=vitasdk-x86_64-linux-gnu-2026-12-07_12-54-11.tar.bz2
base=https://github.com/vitasdk
download() {
    local file="$host/$1" hash=$2 url=$3
    if ! echo "$hash  $file" | sha256sum --check --status; then
        curl --retry 3 -fLsS "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum --check
        mv "$file.part" "$file"
    fi
}

if [[ ! -f "$VITASDK/.spotivita-sdk" || tools/vita3k/sdk.sha256 -nt "$VITASDK/.spotivita-sdk" ]]; then
    download sdk.tbz e560c4ef996fd5bb2cee2e388c3434dc03e22133c51c61d59936a3956c93c1ff \
        "$base/autobuilds/releases/download/sdk-snapshot-20261207.996.1/$sdk"
    python3 -m tarfile -e "$host/sdk.tbz" "$host"
    while read -r hash file; do
        download "$file" "$hash" "$base/packages/releases/download/master/$file"
        tar -xf "$host/$file" -C "$VITASDK/arm-vita-eabi"
    done < tools/vita3k/sdk.sha256
    touch "$VITASDK/.spotivita-sdk"
fi
if [[ ! -x "$host/python/bin/python" ]]; then
    uv venv --clear --python 3.12 "$host/python"
fi
uv pip install --python "$host/python" cmake==3.31.10 ninja==1.13.2 protobuf==4.25.8 \
    protoc-wheel-0==25.3 setuptools==80.10.2 cpplint==2.0.2 pillow==13.0.0
export PATH="$host/python/bin:$VITASDK/bin:$PATH"

tools/submodules.sh
cmake -G Ninja -S . -B "build/$mode" "${flags[@]}"
cmake --build "build/$mode" --parallel "${JOBS:-3}"
arm-vita-eabi-nm "build/$mode/spotivita" > "build/$mode/symbols.txt"
if grep ' w pthread' "build/$mode/symbols.txt"; then
    echo "Weak pthread references" >&2
    exit 1
fi
if [[ "$mode" == release ]]; then
    arm-vita-eabi-strings "build/$mode/spotivita" > "build/$mode/strings.txt"
    if grep -Eq '^(VITA3K|Tidal Pool|probe returned)$' "build/$mode/strings.txt" ||
       grep -Fq "$PWD/" "build/$mode/strings.txt"; then
        echo "Test fixture or local build path in release" >&2
        exit 1
    fi
fi
echo "build/$mode/spotivita.vpk ready, no weak pthread references"
