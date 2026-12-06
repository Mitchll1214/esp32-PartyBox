# Host test build: compiles the pure C core with any C11 compiler.
#
#   sh tools/host_test.sh            # uses cc / gcc / clang / zig cc
#   CC="zig cc" sh tools/host_test.sh
#
# The script never writes into the repository: objects go to $TMPDIR.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="${TMPDIR:-/tmp}/pb_host_test"
mkdir -p "$OUT"

if [ -z "${CC:-}" ]; then
  for cand in cc gcc clang; do
    if command -v "$cand" >/dev/null 2>&1; then
      CC="$cand"
      break
    fi
  done
fi

if [ -z "${CC:-}" ]; then
  if command -v zig >/dev/null 2>&1; then
    CC="zig cc"
  else
    echo "error: no C compiler found (set CC, e.g. CC='zig cc')" >&2
    exit 2
  fi
fi

echo "== host test build ($CC)"
# shellcheck disable=SC2086
$CC -std=c11 -g -O1 -Wall -Wextra -Werror=format -Wno-unused-parameter \
  -I"$ROOT/components/partybox_core/include" \
  "$ROOT"/tests/host/*.c \
  "$ROOT"/components/partybox_core/src/*.c \
  -o "$OUT/pb_tests"

echo "== running"
"$OUT/pb_tests"
