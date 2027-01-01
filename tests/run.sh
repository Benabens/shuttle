#!/bin/sh
# Test runner: every unit-test binary in $BUILD/tests, then every integration
# script in tests/integration (test_*.sh with bash, test_*.py with python3).
#
#   BUILD        build directory holding the binaries (default: build)
#   TEST_FILTER  space-separated words; only tests whose name contains one run
#
# Exit status 77 from a test means "skipped". Output of each test goes to
# $BUILD/test-logs/<name>.log and is printed when the test fails.

BUILD=${BUILD:-build}
FILTER=${TEST_FILTER:-}
SHUTTLE_BIN=$(cd "$BUILD" 2>/dev/null && pwd)
export SHUTTLE_BIN

# Make sanitizer findings fatal so they fail the test that triggered them.
export ASAN_OPTIONS=${ASAN_OPTIONS:-abort_on_error=0:halt_on_error=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}
export TSAN_OPTIONS=${TSAN_OPTIONS:-halt_on_error=1:second_deadlock_stack=1}

LOGS=$BUILD/test-logs
mkdir -p "$LOGS"

pass=0
fail=0
skip=0
failed=""

selected() {
    [ -z "$FILTER" ] && return 0
    for word in $FILTER; do
        case "$1" in *"$word"*) return 0 ;; esac
    done
    return 1
}

run_one() {
    name=$1
    shift
    selected "$name" || return 0
    log=$LOGS/$name.log
    start=$(date +%s)
    "$@" >"$log" 2>&1
    rc=$?
    secs=$(( $(date +%s) - start ))
    detail=$(tail -n 1 "$log" 2>/dev/null)
    case $rc in
    0)
        pass=$((pass + 1))
        printf '  PASS  %-28s %3ss  %s\n' "$name" "$secs" "$detail"
        ;;
    77)
        skip=$((skip + 1))
        printf '  SKIP  %-28s       %s\n' "$name" "$detail"
        ;;
    *)
        fail=$((fail + 1))
        failed="$failed $name"
        printf '  FAIL  %-28s %3ss  (exit %s)\n' "$name" "$secs" "$rc"
        sed 's/^/        | /' "$log" | tail -n 40
        ;;
    esac
}

echo "unit tests ($BUILD/tests)"
for t in "$BUILD"/tests/test_*; do
    [ -x "$t" ] || continue
    run_one "$(basename "$t")" "$t"
done

echo "integration tests (tests/integration)"
for t in tests/integration/test_*.sh tests/integration/test_*.py; do
    [ -f "$t" ] || continue
    case "$t" in
    *.sh) run_one "$(basename "$t")" bash "$t" ;;
    *.py) run_one "$(basename "$t")" python3 "$t" ;;
    esac
done

echo "$pass passed, $fail failed, $skip skipped"
if [ "$fail" -ne 0 ]; then
    echo "failed:$failed"
    exit 1
fi
exit 0
