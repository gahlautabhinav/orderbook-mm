#!/usr/bin/env bash
# Runs every benchmark and writes bench/results/<date>-<label>/.
#   scripts/run_bench.sh baseline
# Builds a separate -march=native Release tree (LOB_NATIVE=ON), regenerates the
# frozen feeds, records the environment, then runs latency (both profiles x both
# stores), pipeline (SPSC/mutex x queue-only/book) and the micro-benchmarks.
# Run on a quiet machine. RUNS defaults to 5 (plus 1 discarded warm-up per tool).
# Measurement protocol: docs/benchmarks.md, "Measurement protocol".
#   SRC=<dir>     build and measure the code in another checkout (a git worktree at
#                 an older commit); this script, the feeds and the results dir stay
#                 in this tree, and env.json records both commits.
#   EXPECT_POWER=ac|battery   abort before measuring if Windows is on the other source.
set -euo pipefail
label=${1:?usage: run_bench.sh <label>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$(cd "${SRC:-$ROOT}" && pwd)
B=${BUILD_DIR:-$HOME/build/lob-engine-bench}
RUNS=${RUNS:-5}
LAT_CPU=4  # latency runs pinned here; the pipeline pins feed=2, book=4 itself
cd "$ROOT"

cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLOB_NATIVE=ON >/dev/null
cmake --build "$B" -j2 --target lobgen lob_latency lob_pipeline lob_micro >/dev/null

OUT=bench/results/$(date +%F)-$label
mkdir -p "$OUT" data
echo "results -> $OUT"

# Check the power state first, so a wrong-state run stops before doing any work.
python3 scripts/env_json.py "$OUT/env.json" "$B" "$RUNS" "$SRC" "$LAT_CPU" "${EXPECT_POWER:-}"

"$B/lobgen" --profile narrow --out data/narrow > "$OUT/gen_narrow.json"
"$B/lobgen" --profile wide --out data/wide > "$OUT/gen_wide.json"
sha256sum data/narrow.itch data/wide.itch > "$OUT/feeds.sha256"

for prof in narrow wide; do
  band=$([ $prof = narrow ] && echo 20000 || echo 65536)
  for store in array map; do
    echo "latency $prof $store"
    taskset -c $LAT_CPU "$B/lob_latency" --feed data/$prof.itch --store $store --band-max $band --runs "$RUNS" --out "$OUT/latency_${prof}_${store}.json"
  done
done
for q in spsc mutex; do
  for book in none array; do
    echo "pipeline $q $book"
    "$B/lob_pipeline" --feed data/narrow.itch --queue $q --book $book --runs "$RUNS" --out "$OUT/pipeline_${q}_${book}.json"
  done
done
echo "micro"
"$B/lob_micro" --benchmark_repetitions="$RUNS" --benchmark_report_aggregates_only=true \
  --benchmark_out="$OUT/micro.json" --benchmark_out_format=json >/dev/null
sed -i "s#$HOME#~#g" "$OUT/micro.json"  # Google Benchmark records the binary's absolute path

python3 scripts/make_table.py "$OUT"
