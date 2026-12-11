#!/usr/bin/env bash
# Runs every benchmark binary once on a 10k-message feed and checks each one
# writes valid JSON. Correctness only: no timing from this is ever reported.
#   scripts/smoke_bench.sh [BUILD_DIR]     (default ~/build/lob-engine)
set -euo pipefail
B=${1:-$HOME/build/lob-engine}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

"$B/lobgen" --profile narrow --n 10000 --out "$T/smoke"
"$B/lob_latency" --feed "$T/smoke.itch" --store array --runs 1 --out "$T/latency_array.json"
"$B/lob_latency" --feed "$T/smoke.itch" --store map --runs 1 --out "$T/latency_map.json"
# CPUs 0 and 1 exist on every runner; the default 2 and 4 may not.
"$B/lob_pipeline" --feed "$T/smoke.itch" --queue spsc --book array --runs 1 --feed-cpu 0 --book-cpu 1 --out "$T/pipeline.json"
"$B/lob_mmsim" --feed "$T/smoke" --out "$T/mm.json"

PY=$(command -v python3 || command -v python)
"$PY" - "$T" <<'EOF'
import json, pathlib, sys
files = sorted(pathlib.Path(sys.argv[1]).glob("*.json"))
for f in files:
    d = json.loads(f.read_text())
    if f.name.startswith("latency_"):
        assert d["rejects"] == 0 and d["unknown_ids"] == 0, (f.name, d["rejects"], d["unknown_ids"])
assert len(files) == 4, files
print(f"smoke-bench: {len(files)} result files OK")
EOF
