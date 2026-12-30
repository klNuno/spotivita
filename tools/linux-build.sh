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
# VitaSDK 2026.08, its supported series, as https://vitasdk.org/channels/2026.08.json
# stood on 2026-12-28: the compiler, then the libraries of tools/vita3k/sdk.sha256.
base=https://github.com/vitasdk
sdk=$base/autobuilds/releases/download/sdk-snapshot-20260825.611.1/vitasdk-x86_64-linux-gnu-2026-08-25_12-51-16.tar.bz2
packages=$base/vitasdk-autobuild/releases/download/packages-2026.08-snapshot-20261228.108.1
download() {
    local file="$host/$1" hash=$2 url=$3
    if ! echo "$hash  $file" | sha256sum --check --status; then
        curl --retry 3 -fLsS "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum --check
        mv "$file.part" "$file"
    fi
}

pins="$sdk $(sha256sum < tools/vita3k/sdk.sha256)"
if [[ "$(cat "$VITASDK/.spotivita-sdk" 2> /dev/null)" != "$pins" ]]; then
    download sdk.tbz ff0e1aa1d968222a98836fcb90ed2cd3e6f5b53074e94d69f8057c718b607a06 "$sdk"
    rm -rf "$VITASDK"
    python3 -m tarfile -e "$host/sdk.tbz" "$host"
    while read -r hash file; do
        download "$file" "$hash" "$packages/$file"
        tar -xf "$host/$file" -C "$VITASDK" --exclude='.[A-Z]*'
    done < tools/vita3k/sdk.sha256
    echo "$pins" > "$VITASDK/.spotivita-sdk"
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
