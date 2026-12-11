# orderbook-mm

A C++20 limit order book and matching engine, fed through a lock-free SPSC queue, with honest latency benchmarks and an Avellaneda–Stoikov market maker whose quotes rest in the real book.

The input is a **synthetic order-entry stream in ITCH 5.0 message layouts**, not NASDAQ data. Real ITCH is a post-match market-data feed; here the same layouts carry orders into this engine ([design notes](docs/design.md#what-the-feed-is)).

```mermaid
flowchart LR
    G["lobgen<br/>synthetic ITCH-5.0-format<br/>order-entry feed"] -->|binary file| F["feed thread<br/>decode"]
    F -->|"lock-free SPSC ring<br/>(batched publication)"| B["book thread<br/>OrderBook#lt;ArrayLevels#gt;"]
    G -.->|".fv sidecar: hidden fair value<br/>(PnL measurement only)"| P
    B -->|"trades → listener"| S["market maker<br/>Avellaneda–Stoikov / fixed spread<br/>(single-threaded replay)"]
    S -->|"post-only quotes rest in the book"| B
    S --> P["PnL legs<br/>spread · adverse selection · inventory"]
    P --> N["lobpy (pybind11)<br/>→ notebook"]
```

The pipeline (feed → SPSC → book) is what the latency benchmarks measure. The market maker runs on a single-threaded, deterministic replay of the same feed, so its results are reproducible.

## What is in it

- **Order book** (`include/lob/`, header-only): one instrument, price-time priority; limit, market, IOC, cancel, partial cancel, replace (ITCH semantics: replace gets a new id and loses priority). Preallocated order pool, intrusive FIFO per level, flat open-addressing id table.
- **Two level stores behind one book template:** `std::map` and a flat price-band array with a bitmap of non-empty levels. Matching code is shared, so the comparison isolates level lookup. A differential test requires both to produce identical trades.
- **Lock-free SPSC ring** between a feed thread and a book thread: cache-line-separated indices, cached remote index, acquire/release, batched publication. Compared with a mutex queue.
- **Benchmarks** with targets committed before the code (git tag `preregistration`), every run's environment recorded, and misses and regressions kept in the log.
- **Market-making simulator:** Avellaneda–Stoikov and a fixed-spread baseline, filled only through queue position, with PnL split exactly into spread capture, adverse selection and inventory.
- **`lobpy`** pybind11 module and an executed analysis notebook.
- **Tests:** GoogleTest typed tests over both stores, differential test, codec round-trip, generator determinism, SPSC ordering under TSan, MM identity / limits / no self-trade, and a pytest for the bindings. CI: Release, ASan+UBSan, TSan and a benchmark smoke run.

## Benchmark results

Synthetic ITCH-5.0-format order-entry feed (5M messages, narrow profile unless noted), single core per thread, **WSL2** on an Intel Core Ultra 5 225H, g++ 13.3, `-O3 -march=native`. **Median of 5 runs after 1 warm-up, never best-of-N.** WSL2 timing is noisier than bare-metal Linux, and profiling uses perf `cpu-clock` sampling only (no hardware counters under WSL2).

Under WSL2 the CPU speed follows the Windows power state, so the full chain was measured in two states defined in advance, and both are reported:

| Pre-registered target (narrow profile) | State A: AC, Best performance | State B: battery, Balanced |
|---|---|---|
| 1. Array book p50 ≤ 100 ns per message | ✅ 36 ns | ✅ 55 ns |
| 2. Array book p99 ≤ 1 µs per message | ✅ 124 ns | ✅ 167 ns |
| 3. Array ≥ 2× faster than map at p99 | ❌ **missed**, 1.49× | ❌ **missed**, 1.68× |
| 4. SPSC feed → book thread, no book, ≥ 20M msgs/s | ✅ 74.12M | ✅ 43.46M (missed before the batching step) |
| 5. End-to-end feed → SPSC → array book ≥ 5M msgs/s | ✅ 19.64M | ✅ 11.46M |

- **Target 3 was missed at every optimization step in both states.** Likely because the narrow profile keeps orders dense near the touch, where `std::map` stays cheap (a hypothesis; not measured). Wide profile (no target): 1.8–2.3× across states and steps.
- **In state A the unoptimized baseline already met targets 1, 2, 4 and 5.** The optimizations are not what made them pass there.
- **One optimization was a regression** (Fibonacci-hashed id table: array p50 79 → 408 ns, in an early run whose power state was not recorded), replaced by low-bit hashing. **One made no measurable difference on the replay feeds** (the array bitmap); its effect shows only in the micro-benchmark built for its worst case. **Batched SPSC publication** gave ×3.3 queue throughput in both states, at a latency cost that was not measured.
- Latency is `steady_clock` around each message; the timer's own overhead (16 ns in state A, 26 ns in state B) is reported, not subtracted.

Full tables per step and per state, per-run values, the protocol and every dead end: [docs/benchmarks.md](docs/benchmarks.md). Why each design choice was made: [docs/design.md](docs/design.md).

Numbers measured at `826a3ff`. Later commits add debug-only asserts, abort-on-pin-failure, a market-making header the benchmarks do not include, and build-file changes (new targets; Google Benchmark made optional); the measured code path and compiler flags are unchanged (`git diff 826a3ff HEAD -- include/ bench/*.cpp bench/*.hpp CMakeLists.txt`).

### Flamegraph

Array book replaying the narrow feed (perf `cpu-clock`, WSL2). Outside one-off file reading and decoding, the time is in the book itself; the `std::unordered_map` that dominated the [baseline flamegraph](docs/img/flamegraph-baseline.svg) is gone.

![flamegraph](docs/img/flamegraph.svg)

## Market making

[`notebooks/mm_pnl.ipynb`](notebooks/mm_pnl.ipynb), executed end to end by `scripts/run_notebook.sh`. One 2M-message narrow feed, seed 42, units ticks × shares:

| | Avellaneda–Stoikov | Fixed ±1 tick |
|---|---|---|
| Fills | 4,738 | 6,731 |
| Spread capture | 338,100 | 479,100 |
| Adverse selection | −23,000 | −61,200 |
| Residual inventory | 7,900 | 207,900 |
| **Total** | 323,000 | 625,800 |
| Max \|inventory\| (limit 1000 shares) | 400 | 1000 |

How to read this:
- **Avellaneda–Stoikov is not the winner here.** The fixed quoter's higher total comes mostly from a directional inventory position that drifted its way on this seed. Across seeds 42–46 its residual inventory leg ranges from −125,400 to +207,900, while Avellaneda–Stoikov's stays within ±17,100. What Avellaneda–Stoikov shows is **inventory control**, not more profit, and its parameters (γ = 0.1, k = 1.5) are not fitted.
- **The ±1 baseline was chosen after looking:** the default ±2 filled only 530 times in 2M messages.
- **Adverse selection depends on the informed share of the flow.** At the generator's default (10 % of marketable orders informed) it is not distinguishable from noise across 5 seeds; from 25 % up it is negative for every seed and strategy. Neither strategy detects or handles informed flow; this measures what informed flow does to a quoter's fills.
- Caveats: synthetic flow; replayed orders do not react to the quotes (no market impact beyond queue displacement); no fees; overlapping markout windows make the adverse/residual split approximate.

## Build and run

Linux (tested on Ubuntu 24.04 under WSL2; the CI workflow targets `ubuntu-latest`), g++ ≥ 13, CMake ≥ 3.25.

```bash
sudo apt install cmake ninja-build g++ libgtest-dev libbenchmark-dev pybind11-dev python3-dev python3-numpy python3-pytest
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build                      # unit, differential and binding tests

mkdir -p data
./build/lobgen --profile narrow --n 1000000 --out data/narrow    # writes data/narrow.itch + .fv
./build/lob_latency --feed data/narrow.itch --store array --runs 5 --out -
./build/lob_pipeline --feed data/narrow.itch --queue spsc --book array --runs 5 --out -
./build/lob_mmsim --feed data/narrow --strategy as
```

Options: `-DLOB_NATIVE=ON` (benchmark builds, `-march=native`), `-DLOB_SANITIZE=address,undefined` or `thread`, `-DLOB_BUILD_PYTHON=OFF`. Google Benchmark is optional (`lob_micro` is skipped without it). The pipeline pins its threads to CPUs 2 and 4 by default (`--feed-cpu`, `--book-cpu`) and aborts if it cannot.

## Reproduce every number

| What | Command | Output |
|---|---|---|
| Latency, pipeline and micro-benchmarks for one commit | `scripts/run_bench.sh <label>` | `bench/results/<date>-<label>/` |
| The full optimization chain in one power state | `scripts/run_chain.sh ac\|battery` | four results dirs |
| Tables from results | `python3 scripts/make_table.py <dir>`, `python3 scripts/chain_table.py ac\|battery` | Markdown in `docs/benchmarks.md` |
| Flamegraph | `scripts/flamegraph.sh` | `docs/img/flamegraph.svg` |
| Market-making notebook | `scripts/run_notebook.sh` (Python deps: `requirements.txt`, numpy < 2) | `notebooks/mm_pnl.ipynb` |
| Benchmark smoke test (CI) | `scripts/smoke_bench.sh <build dir>` | pass / fail only |

Each protocol results dir (`*-ac-*`, `*-battery-*`) holds the raw JSON plus `env.json` (CPU, ISA flags, kernel, compiler, flags, commit, dirty flag, Windows power state) and `feeds.sha256`. The earlier dirs predate the power fields and feed hashes; see "Earlier runs, for the record" in `docs/benchmarks.md`. Host name and local paths are blanked by `scripts/redact_results.py`; nothing else in the files is changed. Your numbers will differ on other hardware; the protocol and the relative results are what should carry over.

## Layout

```
include/lob/   order_book, map_levels, array_levels, id_map, itch, spsc, pipeline, gen, mm (header-only)
tools/         lobgen (feed generator), mmsim (market-making run → JSON)
bench/         latency, pipeline, micro (Google Benchmark); results/ (raw JSON, committed)
tests/         GoogleTest suites
python/        lobpy bindings + pytest
notebooks/     mm_pnl.ipynb
scripts/       benchmark, table, flamegraph, notebook and redaction scripts
docs/          benchmarks.md (targets, protocol, results), design.md, img/
```

## Roadmap (v1.1)

- Replay a real NASDAQ ITCH 5.0 sample file as book-building (the decoder handles A, D, X, U and E; F and C are still needed).
- A static replay viewer: the ladder with the market maker's quotes, inventory and PnL, from JSON exported by `lobpy`.

## AI assistance

Claude (Anthropic) helped with code and drafts: the implementation, the benchmark scripts and runs, and drafts of these docs. Abhinav Gahlaut owns the design decisions, the pre-registered targets and the reviews, and set the machine's power states for the measured runs.

## License

MIT, see [LICENSE](LICENSE).
