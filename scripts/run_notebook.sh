#!/usr/bin/env bash
# Executes notebooks/mm_pnl.ipynb end to end from a clean kernel, in place, so the
# committed outputs are exactly what the code produces.
#   scripts/run_notebook.sh
# Needs the lobpy module (build with LOB_BUILD_PYTHON=ON) and the venv from
# requirements.txt. LOBPY_DIR overrides where lobpy is loaded from.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VENV=${VENV:-$HOME/venvs/orderbook-mm}
export LOBPY_DIR=${LOBPY_DIR:-$HOME/build/lob-engine}
cmake --build "$LOBPY_DIR" -j2 --target lobpy >/dev/null
"$VENV/bin/jupyter" nbconvert --to notebook --execute --inplace \
  --ExecutePreprocessor.timeout=1800 "$ROOT/notebooks/mm_pnl.ipynb"
