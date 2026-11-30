#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
cd "$SCRIPT_DIR"

if ! command -v cmake >/dev/null || ! command -v g++ >/dev/null; then
    echo "ERROR: cmake and g++ are required"
    exit 1
fi

if ! ldconfig -p | grep -q 'libdxrt\.so'; then
    echo "ERROR: libdxrt.so is not installed"
    exit 1
fi
if ! ldconfig -p | grep -q 'libfftw3\.so'; then
    echo "ERROR: libfftw3 is not installed"
    exit 1
fi
if ! ldconfig -p | grep -q 'libasound\.so'; then
    echo "ERROR: libasound is not installed"
    exit 1
fi
if [[ ! -f "$SCRIPT_DIR/third_party/alsa/alsa/asoundlib.h" ]]; then
    echo "ERROR: vendored ALSA headers are missing"
    exit 1
fi
if [[ ! -s "$SCRIPT_DIR/models/resnet18_v1.dxnn" ]]; then
    echo "ERROR: models/resnet18_v1.dxnn is missing"
    exit 1
fi

cmake -S "$SCRIPT_DIR" -B "$SCRIPT_DIR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$SCRIPT_DIR/build" -j"$(nproc)"
cmake -S "$SCRIPT_DIR/firmware/pico_hid_bridge" \
    -B "$SCRIPT_DIR/firmware/pico_hid_bridge/build-host"
cmake --build "$SCRIPT_DIR/firmware/pico_hid_bridge/build-host"
ctest --test-dir "$SCRIPT_DIR/build" --output-on-failure
ctest --test-dir "$SCRIPT_DIR/firmware/pico_hid_bridge/build-host" \
    --output-on-failure

if [[ -z "${PICO_SDK_PATH:-}" ]]; then
    echo "PICO_SDK_PATH is unset; host protocol tests passed."
    echo "Set PICO_SDK_PATH and rerun firmware/pico_hid_bridge/build.sh to flash."
fi

echo "setup complete"
