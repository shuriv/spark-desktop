#!/usr/bin/env bash
# Spark Desktop - Linux x86_64 production build (tdesktop v7.4.1).
#
# Implements the official docs/building-linux.md matrix:
#   CMake >= 3.25, Ninja, GCC >= 12 (or Clang >= 16), Qt 6.8+,
#   Python 3.10+, Perl, Git, pkg-config, >= 20 GiB free disk.
#
# Usage:
#   bash build_linux_prod.sh --tdesktop-root /path/to/tdesktop \
#                            --archive-root /path/to/spark_desktop_prod \
#                            [--jobs N] [--prepare-only] [--build-only]
set -euo pipefail

TDESKTOP_TAG="v7.4.1"
TDESKTOP_ROOT=""
ARCHIVE_ROOT=""
JOBS="$(nproc 2>/dev/null || echo 4)"
PREPARE_ONLY=0
BUILD_ONLY=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --tdesktop-root) TDESKTOP_ROOT="$2"; shift 2 ;;
    --archive-root)  ARCHIVE_ROOT="$2";  shift 2 ;;
    --jobs)          JOBS="$2";          shift 2 ;;
    --prepare-only)  PREPARE_ONLY=1;     shift ;;
    --build-only)    BUILD_ONLY=1;       shift ;;
    -h|--help)       sed -n '2,20p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

[[ -n "$TDESKTOP_ROOT" && -n "$ARCHIVE_ROOT" ]] || {
  echo "--tdesktop-root and --archive-root are required" >&2; exit 2; }

require_tool() {
  local name="$1" min="${2:-}"
  command -v "$name" >/dev/null 2>&1 || {
    echo "MISSING prerequisite: $name (see README_BUILD.md)" >&2; exit 1; }
  if [[ -n "$min" ]]; then
    local raw found want
    raw="$("$name" --version 2>&1 | head -n1 || true)"
    found="$(echo "$raw" | grep -oE '[0-9]+' | head -n1 || echo 0)"
    want="$(echo "$min" | grep -oE '[0-9]+' | head -n1 || echo 0)"
    if (( found < want )); then
      echo "$name is older than $min (found: $raw)" >&2; exit 1
    fi
  fi
  printf '  OK  %-12s -> %s\n' "$name" "$(command -v "$name")"
}

echo "=== Spark Desktop linux64 build / upstream ${TDESKTOP_TAG} ==="
echo "  tdesktop : ${TDESKTOP_ROOT}"
echo "  archive  : ${ARCHIVE_ROOT}"

[[ -f "${TDESKTOP_ROOT}/Telegram/CMakeLists.txt" ]] || {
  echo "MISSING tdesktop checkout: ${TDESKTOP_ROOT}" >&2; exit 1; }
[[ -f "${ARCHIVE_ROOT}/MANIFEST.sha256" ]] || {
  echo "MISSING Spark archive manifest" >&2; exit 1; }

require_tool cmake 3.25
require_tool ninja
require_tool python3 3.10
require_tool perl
require_tool git
require_tool cargo 1.82
require_tool rustc 1.82
require_tool pkg-config
if command -v g++ >/dev/null 2>&1; then require_tool g++ 12
elif command -v clang++ >/dev/null 2>&1; then require_tool clang++ 16
else echo "MISSING prerequisite: g++ >= 12 or clang++ >= 16" >&2; exit 1; fi

free_gib="$(df -BG --output=avail "${TDESKTOP_ROOT}" | tail -n1 | tr -dc '0-9')"
if (( free_gib < 20 )); then
  echo "Need >= 20 GiB free disk (found ${free_gib} GiB)" >&2; exit 1
fi
echo "  OK  disk: ${free_gib} GiB free"

if [[ "$BUILD_ONLY" -eq 0 ]]; then
  echo "=== Fetching Qt 6.8+ / preparing dependency tree ==="
  # tdesktop's Linux flow expects Qt via aqtinstall or the distro packages.
  # When QT_ROOT_DIR is unset we rely on the system Qt 6.8+ installation.
  if [[ -n "${QT_ROOT_DIR:-}" ]]; then
    export CMAKE_PREFIX_PATH="${QT_ROOT_DIR}${CMAKE_PREFIX_PATH:+:${CMAKE_PREFIX_PATH}}"
  else
    require_tool qmake6
    QT_ROOT_DIR="$(qmake6 -query QT_INSTALL_PREFIX)"
    export CMAKE_PREFIX_PATH="${QT_ROOT_DIR}${CMAKE_PREFIX_PATH:+:${CMAKE_PREFIX_PATH}}"
  fi
  echo "  Qt: ${QT_ROOT_DIR}"
  if [[ "${PREPARE_ONLY}" -eq 1 ]]; then
    echo "=== --prepare-only: prerequisites ready, exiting ==="
    exit 0
  fi
fi

echo "=== Applying Spark sources (checksum verified) ==="
python3 "${ARCHIVE_ROOT}/scripts/apply_spark_sources.py" \
  --archive "${ARCHIVE_ROOT}" --tdesktop-root "${TDESKTOP_ROOT}"

echo "=== Running anchor integrator ==="
python3 "${ARCHIVE_ROOT}/scripts/integrate_spark_prod.py" \
  --tdesktop-root "${TDESKTOP_ROOT}" --tag "${TDESKTOP_TAG}"
python3 "${ARCHIVE_ROOT}/scripts/integrate_spark_prod.py" \
  --tdesktop-root "${TDESKTOP_ROOT}" --tag "${TDESKTOP_TAG}" --verify

BUILD_DIR="${TDESKTOP_ROOT}/out/Release"
mkdir -p "${BUILD_DIR}"

echo "=== CMake configure (Ninja / GCC x86_64) ==="
cmake -G Ninja \
  -S "${TDESKTOP_ROOT}/Telegram" \
  -B "${BUILD_DIR}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_STANDARD=20 \
  -DTDESKTOP_API_TEST=OFF \
  -DDESKTOP_APP_DISABLE_AUTOUPDATE=ON \
  -DDESKTOP_APP_SPECIAL_TARGET="" \
  -DSPARK_ENABLE_RUST_BACKEND="${SPARK_ENABLE_RUST_BACKEND:-ON}" \
  -DSPARK_GGML_UNIFIED=ON \
  -DSPARK_HAS_SQLITE_VEC=ON \
  -DSPARK_ENABLE_ONNX=ON \
  -DSPARK_ENABLE_PLUGINS=ON \
  -DTDESKTOP_API_ID="${TDESKTOP_API_ID:-}" \
  -DTDESKTOP_API_HASH="${TDESKTOP_API_HASH:-}" \
  -DSPARK_ONNXRUNTIME_ROOT="${SPARK_ONNXRUNTIME_ROOT:-}" \
  -DSPARK_RPL_INCLUDE_DIR="${SPARK_RPL_INCLUDE_DIR:-}"

echo "=== Build (${JOBS} jobs) ==="
cmake --build "${BUILD_DIR}" --parallel "${JOBS}" --config Release

BINARY="${BUILD_DIR}/Telegram"
[[ -f "${BINARY}" ]] || { echo "MISSING built binary: ${BINARY}" >&2; exit 1; }
echo "=== BUILD OK: ${BINARY} ($(stat -c %s "${BINARY}") bytes) ==="
