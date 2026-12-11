"""Smoke test for the lobpy bindings (run by ctest with PYTHONPATH = build dir)."""
import tempfile
from pathlib import Path

import numpy as np
import pytest

import lobpy


@pytest.fixture(scope="module")
def feed():
    with tempfile.TemporaryDirectory() as d:
        prefix = str(Path(d) / "narrow")
        info = lobpy.generate("narrow", 42, 50_000, prefix)
        yield prefix, info


def test_generate_reports_mix(feed):
    _, info = feed
    assert sum(info["mix"].values()) == 50_000
    assert info["band_max"] == 20_000


@pytest.mark.parametrize("strategy", ["as", "fixed"])
def test_pnl_identity(feed, strategy):
    prefix, _ = feed
    r = lobpy.run_mm(prefix, {"strategy": strategy})
    assert r["spread"] + r["inventory_leg"] == r["total"]
    assert len(r["inventory"]) == 50_000 == len(r["fv"]) == len(r["ex_mm_mid2"])
    # Arrays hold real per-element data (a pybind11/NumPy ABI mismatch once gave stride 0).
    assert len(np.unique(r["fv"])) > 1 and len(np.unique(r["fill_seq"])) > 1
    # Total recomputed in numpy from the fills alone matches the C++ figure.
    cash = -np.sum(r["fill_side"].astype(np.int64) * r["fill_qty"] * r["fill_px"])
    assert cash + r["inventory"][-1] * r["fv"][-1] == r["total"]


def test_unknown_param_raises(feed):
    prefix, _ = feed
    with pytest.raises(ValueError):
        lobpy.run_mm(prefix, {"gama": 0.1})


def test_missing_feed_raises(tmp_path):
    with pytest.raises(RuntimeError):
        lobpy.run_mm(str(tmp_path / "nope"), {})


@pytest.mark.parametrize("params", [{"gamma": 0.0}, {"quote_size": 0}, {"gamma": "x"}, {"vol_window": -1}])
def test_bad_param_values_raise(feed, params):
    prefix, _ = feed
    with pytest.raises(ValueError):
        lobpy.run_mm(prefix, params)


def test_generate_rejects_bad_input(tmp_path):
    with pytest.raises(ValueError):
        lobpy.generate("narrow", 42, 100, str(tmp_path / "x"), informed=2.0)
    with pytest.raises(RuntimeError):
        lobpy.generate("narrow", 42, 100, str(tmp_path / "missing_dir" / "x"))
