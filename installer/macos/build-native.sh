#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ -z "${QT_ROOT_DIR:-}" ]]; then cmake -P tools/qt-sdk.cmake; fi
export STAGE_DIR="${STAGE_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/scribadev.XXXXXXXX")}"
exec bash tools/native-macos.sh "$@"
