#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
MODE="${1:-bounded}"
shift || true

case "$MODE" in
    bounded) BINARY="$SCRIPT_DIR/build/recognize_bounded" ;;
    spsc) BINARY="$SCRIPT_DIR/build/recognize_spsc" ;;
    *)
        echo "Usage: ./run.sh [bounded|spsc] [recognizer arguments]" >&2
        exit 2
        ;;
esac

if [[ ! -x "$BINARY" ]]; then
    echo "Binary missing. Run ./setup.sh first." >&2
    exit 1
fi

exec "$BINARY" --config "$SCRIPT_DIR/audio_hid.json" "$@"
