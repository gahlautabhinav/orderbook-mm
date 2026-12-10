#!/usr/bin/env bash
# Runs every benchmark and writes bench/results/<date>-<label>/.
#   scripts/run_bench.sh baseline
# Builds a separate -march=native Release tree (LOB_NATIVE=ON), regenerates the
# frozen feeds, records the environment, then runs latency (both profiles x both
# stores), pipeline (SPSC/mutex x queue-only/book) and the micro-benchmarks.
# Run on a quiet machine. RUNS defaults to 5 (plus 1 discarded warm-up per tool).
set -euo pipefail
label=${1:?usage: run_bench.sh <label>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${BUILD_DIR:-$HOME/build/lob-engine-bench}
RUNS=${RUNS:-5}
cd "$ROOT"

cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLOB_NATIVE=ON >/dev/null
cmake --build "$B" -j2 --target lobgen lob_latency lob_pipeline lob_micro >/dev/null

OUT=bench/results/$(date +%F)-$label
mkdir -p "$OUT" data
echo "results -> $OUT"

"$B/lobgen" --profile narrow --out data/narrow > "$OUT/gen_narrow.json"
"$B/lobgen" --profile wide --out data/wide > "$OUT/gen_wide.json"

python3 - "$OUT/env.json" "$B" "$RUNS" <<'EOF'
import json, os, platform, re, shutil, subprocess, sys
out, build, runs = sys.argv[1], sys.argv[2], int(sys.argv[3])
cpu = open('/proc/cpuinfo').read()
model = re.search(r'model name\s*:\s*(.*)', cpu).group(1).strip()
flags = re.search(r'^flags\s*:\s*(.*)$', cpu, re.M).group(1).split()
isa = sorted(f for f in flags if f.startswith(('avx', 'sse4', 'bmi', 'fma')))
cache = dict(l.split('=', 1) for l in open(os.path.join(build, 'CMakeCache.txt')) if '=' in l and not l.startswith(('#', '//')))
get = lambda k: next((v.strip() for kk, v in cache.items() if kk.split(':')[0] == k), '')
sh = lambda *c: subprocess.run(c, capture_output=True, text=True).stdout.strip()
# WSL2: CPU speed follows the Windows power state (AC vs battery, power plan), which
# /proc/cpuinfo does not show. Record it so runs in different states are not compared.
ps = shutil.which('powershell.exe')
win = sh(ps, '-NoProfile', '-Command',
         '$b=(Get-CimInstance Win32_Battery).BatteryStatus; "battery_status=$b"; powercfg /getactivescheme') if ps else ''
bat = re.search(r'battery_status=(\d*)', win)
scheme = re.search(r'\((.*)\)', win)
json.dump({
    'cpu_model': model, 'isa_flags': isa, 'nproc': os.cpu_count(),
    'kernel': platform.release(), 'wsl2': 'microsoft' in platform.release().lower(),
    'compiler': sh('g++', '--version').splitlines()[0],
    'build_type': get('CMAKE_BUILD_TYPE'), 'cxx_flags_release': get('CMAKE_CXX_FLAGS_RELEASE'),
    'lob_native': get('LOB_NATIVE'), 'extra_flags': '-Wall -Wextra -Wpedantic' + (' -march=native' if get('LOB_NATIVE') == 'ON' else ''),
    'git_commit': sh('git', 'rev-parse', 'HEAD'), 'git_dirty': bool(sh('git', 'status', '--porcelain', '--untracked-files=no')),
    'runs': runs, 'warmup_runs': 1, 'seeds': {'narrow': 42, 'wide': 43},
    'windows_ac_power': (bat.group(1) == '2') if bat and bat.group(1) else None,  # None: no battery / not WSL
    'windows_power_plan': scheme.group(1) if scheme else None,
}, open(out, 'w'), indent=2)
EOF

for prof in narrow wide; do
  band=$([ $prof = narrow ] && echo 20000 || echo 65536)
  for store in array map; do
    echo "latency $prof $store"
    "$B/lob_latency" --feed data/$prof.itch --store $store --band-max $band --runs "$RUNS" --out "$OUT/latency_${prof}_${store}.json"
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

python3 scripts/make_table.py "$OUT"
