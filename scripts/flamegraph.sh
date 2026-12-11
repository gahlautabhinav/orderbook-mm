#!/usr/bin/env bash
# CPU flamegraph of the array book on the narrow feed (batch path, no per-message timer).
#   scripts/flamegraph.sh            -> docs/img/flamegraph.svg
# WSL2: plain `perf` fails (kernel mismatch), so the linux-tools binary is called
# directly, and only cpu-clock sampling is available (no hardware counters).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${BUILD_DIR:-$HOME/build/lob-engine-bench}
P=$(ls -d /usr/lib/linux-tools/*-generic | tail -1)/perf
FG=$HOME/tools/FlameGraph
cd "$ROOT"
[ -d "$FG" ] || git clone --depth 1 https://github.com/brendangregg/FlameGraph "$FG"
[ -f data/narrow.itch ] || { echo "run scripts/run_bench.sh first (generates data/)"; exit 1; }
cmake --build "$B" -j2 --target lob_latency >/dev/null

tmp=$(mktemp -d)
"$P" record -e cpu-clock -F 499 --call-graph dwarf -o "$tmp/perf.data" -- \
  "$B/lob_latency" --feed data/narrow.itch --store array --runs 3 --timed 0 --out /dev/null
"$P" script -i "$tmp/perf.data" 2>/dev/null | "$FG/stackcollapse-perf.pl" | "$FG/flamegraph.pl" \
  --title "orderbook-mm @ $(git rev-parse --short HEAD): array book, narrow feed (perf cpu-clock, WSL2)" --width 1200 > docs/img/flamegraph.svg
rm -rf "$tmp"
echo "docs/img/flamegraph.svg"
