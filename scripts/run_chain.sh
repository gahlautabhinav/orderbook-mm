#!/usr/bin/env bash
# Measures the declared optimization chain in one power state, per the
# "Measurement protocol" in docs/benchmarks.md.
#   scripts/run_chain.sh ac        # state A
#   scripts/run_chain.sh battery   # state B
# Each commit is built from its own clean worktree under ~/wt and measured with
# EXPECT_POWER set, so a run in the wrong power state aborts before measuring.
# Results: bench/results/<date>-<state>-<step>/.
set -euo pipefail
state=${1:?usage: run_chain.sh ac|battery}
[[ $state = ac || $state = battery ]] || { echo "state must be ac or battery" >&2; exit 2; }
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
CHAIN=(baseline:041beb4 opt1b:9119217 opt2:712dac1 opt3:826a3ff)

for entry in "${CHAIN[@]}"; do
  step=${entry%%:*} sha=${entry#*:}
  wt=$HOME/wt/$sha
  [ -e "$wt" ] || git worktree add -q --detach "$wt" "$sha"
  echo "=== $state $step ($sha)"
  SRC=$wt BUILD_DIR=$HOME/build/wt-$sha EXPECT_POWER=$state \
    scripts/run_bench.sh "$state-$step" | sed -n '/^map p99/p;/^| [1-5]\./p'
done
