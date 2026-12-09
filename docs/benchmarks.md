# Benchmarks

This file is committed **before any engine, generator or benchmark code exists** (git tag `preregistration`).
The targets and the generator spec below are frozen at that commit. Check with:

```
git show preregistration --stat
git log --oneline preregistration..HEAD -- docs/benchmarks.md
```

## Pre-registered targets

Measured on the **narrow** profile, single core, WSL2 (Ubuntu 24.04), g++ 13.3, `-O3 -march=native`.

| # | Metric | Target |
|---|--------|--------|
| 1 | Array book, per-message latency p50 | ≤ 100 ns |
| 2 | Array book, per-message latency p99 | ≤ 1 µs |
| 3 | Array book vs `std::map` book at p99 | ≥ 2× faster |
| 4 | SPSC queue throughput (feed thread → book thread, no book) | ≥ 20M msgs/s |
| 5 | End-to-end feed → SPSC → array book | ≥ 5M msgs/s |

- Misses are reported as misses. Targets are not changed after this commit.
- The **wide** profile is run and reported for both level stores, with no target. It exists to show the array store's weak case and is reported even if the array store loses.
- Per-message latency is timed with `std::chrono::steady_clock` around each message. The timer's own overhead is measured and reported, not subtracted. A batch run with no per-message timer is reported beside it (total time / message count = mean ns/msg).
- Benchmark builds use `-march=native`, so numbers are specific to the CPU they ran on. Every result file records the CPU model and its ISA flags (e.g. avx2, avx512*) from `/proc/cpuinfo`. Test and CI builds are generic (no `-march=native`).
- WSL2 timing is noisier than bare-metal Linux. Profiling uses perf `cpu-clock` sampling only (no hardware counters under WSL2).

## Frozen generator spec

The synthetic feed is an order-entry stream in ITCH 5.0 message layouts. Real ITCH is a post-match market-data feed; here the layouts are reused for orders that our own engine matches.

| Parameter | Narrow (default) | Wide (stress) |
|-----------|------------------|---------------|
| Seed | 42 | 43 |
| Messages per run | 5 000 000 | 5 000 000 |
| Start fair value | 10 000 ticks | 10 000 ticks |
| Fair value walk: ±1 tick step probability per message | 0.01 | 0.1 |
| Passive add offset from fair value (ticks) | 1 + Geometric(p = 0.3), capped at 50 | Uniform{1 … 2 000} |
| Array store price band | [0, 20 000) | [0, 65 536) |

Common to both profiles:

- 1 tick = $0.01. ITCH price field = ticks × 100.
- **Message type mix (drawn):** Add 50 %, Delete 25 %, partial cancel (X) 10 %, Replace (U) 5 %, Market 5 %, IOC 5 %.
- **Depth rule:** target D = 5 000 live orders. If live orders > D, a drawn Add becomes a Delete. If live orders = 0, a drawn Delete / X / Replace becomes an Add. The realized mix and maximum live order count are measured and reported with every result.
- Deletes, partial cancels and replaces pick a uniformly random live order. A partial cancel removes 100 × Uniform{1 … lots − 1} shares, or the whole order if it is 1 lot. A replace draws a new price (same offset rule) and a new size, and gets a new order id.
- **Order size:** 100 × (1 + Geometric(p = 0.5)) shares, capped at 1 000.
- **Side:** passive adds pick a side uniformly; buy price = fair value − offset, sell price = fair value + offset.
- **IOC price:** opposite best + Uniform{0, 1, 2} ticks (fair value ± 2 if the opposite side is empty). Market orders carry no price.
- **Informed flow:** 10 % of Market and IOC orders take side = sign(fv[t + 100] − fv[t]) (random if zero); the rest pick a side uniformly.
- **Timestamps:** message index × 100 ns.
- **Order ids:** sequential from 1.
- **Out-of-band prices** (outside the array store's band): rejected and counted, never clamped or rerouted. The reject count appears in every result file.
- The generator also writes the fair value per message to a sidecar file (`.fv`). It is used only to measure market-making PnL, never by the strategy or the book.

### Clarifications (added before any generator code; no values changed)

Phase 0 review found conventions the text above leaves open. These pin them down without changing any value:

- **Geometric(p)** = number of failures before the first success, support {0, 1, 2, …} (as `std::geometric_distribution`). So the minimum passive offset is 1 tick and the minimum size is 100 shares.
- **Fair value walk:** for each message, with the profile's probability a step happens; its direction is +1 or −1 with equal probability. Start value fv₋₁ = 10 000; fv[t] is the value *after* message t's step. The `.fv` sidecar holds fv[t] for each message t.
- **Informed look-ahead:** fv[min(t + 100, n − 1)] − fv[t]. Each Market/IOC order is informed with an independent Bernoulli(0.10) draw.
- **IOC price:** k = Uniform{0, 1, 2}. Buy: best ask + k. Sell: best bid − k. Opposite side empty: buy fv + 2, sell fv − 2.
- **Message type:** drawn independently per message from the categorical mix. Depth-rule substitutions are counted under the type actually emitted.
- **Partial cancel of a 1-lot order:** emitted as X for the full quantity (the book treats it as a full cancel); counted as X.
- **Order ids:** one sequential counter from 1, shared by Add, Market and IOC orders and by the new id of a Replace.
- **How targets are judged:** per configuration, one warm-up run is discarded, then 5 measured runs. Latency targets use the median across the 5 runs of each run's p50 / p99. Throughput targets use the median msgs/s of the 5 runs. Target 3 compares median map p99 with median array p99. Never best-of-N.

**Disclosure rule:** any change to these values after the `preregistration` commit counts as tuning and is disclosed in the README with the commit hash.

## Results

Filled in by Phase 2, generated by `scripts/make_table.py` from `bench/results/`.

## Optimization log

Filled in by Phase 2. One row per attempt (change, commit, before → after p50/p99, kept or reverted), including attempts that did not help.
