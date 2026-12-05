#!/bin/sh
# Builds the library once per planted bug and checks that the tests catch every one.
# Each bug must make its targeted hand-written test fail AND make the differential
# fuzzer (fixed seeds) report a mismatch. Usage: scripts/planted-bugs.sh [BUILD_DIR]
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-"${TMPDIR:-/tmp}/tillerbook-planted"}
jobs=${JOBS:-4}

describe() {
    case "$1" in
        1) echo "replace with a size increase keeps time priority" ;;
        2) echo "iceberg refresh keeps time priority" ;;
        3) echo "fill-or-kill skips its liquidity check and partially fills" ;;
        4) echo "post-only order is allowed to cross the spread" ;;
        5) echo "self-trade decrement leaves a zero-quantity order in the book" ;;
        6) echo "auction ignores the minimum-imbalance rule" ;;
        7) echo "stops see only the final trade price of a sweep" ;;
    esac
}

target_test() {
    case "$1" in
        6) echo test_auction ;;
        *) echo test_engine ;;
    esac
}

caught=0
total=0
for bug in 1 2 3 4 5 6 7; do
    total=$((total + 1))
    cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DTILLERBOOK_BUG="$bug" >/dev/null
    cmake --build "$build" -j "$jobs" --target test_engine test_auction test_diff >/dev/null
    t=$(target_test "$bug")
    unit=missed
    fuzz=missed
    if ! "$build/$t" >/dev/null 2>&1; then unit=caught; fi
    if ! TILLERBOOK_FUZZ_COUNT=200000 "$build/test_diff" >/dev/null 2>&1; then fuzz=caught; fi
    printf 'bug %s (%s): %s %s, differential fuzz %s\n' "$bug" "$(describe "$bug")" "$t" "$unit" "$fuzz"
    if [ "$unit" = caught ] && [ "$fuzz" = caught ]; then caught=$((caught + 1)); fi
done

# leave the build directory clean of planted code
cmake -S "$root" -B "$build" -DTILLERBOOK_BUG=0 >/dev/null
echo "$caught of $total planted bugs caught by both checks"
[ "$caught" -eq "$total" ]
