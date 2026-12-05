#!/bin/sh
# Configure, build and test. Works from any directory.
#   ./build.sh            release build + tests
#   ./build.sh asan       AddressSanitizer + UndefinedBehaviorSanitizer build + tests
#   ./build.sh session    release build, then regenerate web/session.json
# BUILD_DIR overrides the output directory (default: out/ in the project).
set -eu

root=$(cd "$(dirname "$0")" && pwd)
mode=${1:-release}
jobs=${JOBS:-4}

case "$mode" in
    release|session) dir=${BUILD_DIR:-"$root/out/release"}; flags="-DCMAKE_BUILD_TYPE=Release" ;;
    asan) dir=${BUILD_DIR:-"$root/out/asan"}; flags="-DCMAKE_BUILD_TYPE=Debug -DTILLERBOOK_SANITIZE=ON" ;;
    *) echo "usage: $0 [release|asan|session]" >&2; exit 2 ;;
esac

# shellcheck disable=SC2086
cmake -S "$root" -B "$dir" $flags
cmake --build "$dir" -j "$jobs"

if [ "$mode" = session ]; then
    "$dir/tillerbook" session --seed 2026 "$root/web/session.json"
    exit 0
fi

if [ "$mode" = asan ]; then
    TILLERBOOK_FUZZ_COUNT=${TILLERBOOK_FUZZ_COUNT:-40000} ctest --test-dir "$dir" --output-on-failure
else
    ctest --test-dir "$dir" --output-on-failure
fi
