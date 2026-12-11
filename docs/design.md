# Design notes

Why the engine is built the way it is, and what each choice costs. Measured numbers are in [benchmarks.md](benchmarks.md); this file links to them rather than repeating them.

## What the feed is

The input is a **synthetic order-entry stream in NASDAQ TotalView-ITCH 5.0 message layouts** (2-byte big-endian length prefix, big-endian fields, 6-byte nanosecond timestamp; `A`, `X`, `D`, `U`, `E`), plus two extension types of our own, `m` (market) and `i` (IOC), because ITCH has no message for orders that never rest.

Real ITCH is a **post-match market-data feed**: it reports what an exchange's engine already did. Here the same layouts carry orders *into* our own matching engine. Replaying a real ITCH file would be book-building, not matching. The decoder handles `E` for that case, but v1 neither generates nor replays real ITCH. Nothing in this repo processes NASDAQ data.

The generator (`tools/lobgen.cpp`, `include/lob/gen.hpp`) follows a spec frozen before any engine code existed (git tag `preregistration`; spec in [benchmarks.md](benchmarks.md#frozen-generator-spec)). It also writes the hidden fair value per message to a `.fv` sidecar. Only the market-making PnL measurement reads it.

## Order book

`OrderBook<Levels, Listener>` in `include/lob/order_book.hpp`: one instrument, price-time priority, limit / market / IOC / cancel / partial cancel / replace. Prices are integer ticks; there is no floating point in the book.

| Choice | Why | Cost / ceiling |
|---|---|---|
| **One book templated on the level store** (`MapLevels` or `ArrayLevels`) | The matching loop, order pool and FIFO are shared, so a map-vs-array difference comes from level lookup alone. Typed tests and a differential test run both stores on the same input and require identical trades. | Template code; both stores must offer the same small interface. |
| **Templated listener, not virtual callbacks** | `NullListener` compiles to nothing in the latency benchmark; the MM simulator and tests use real listeners. | Listeners must not call back into the book mid-update (documented). |
| **Preallocated order pool + free list** | No allocation on the hot path; order slots are reused, so they stay warm in cache. | Fixed capacity chosen at construction (2²⁰ in the benchmarks); pool exhaustion is a counted reject. |
| **Intrusive doubly linked FIFO per level** (pool indices, not pointers) | O(1) cancel from anywhere in the queue; 32-bit links keep an order small. | Walking a long queue is pointer chasing. |
| **Replace (`U`) gets a new id and loses priority**; partial cancel (`X`) keeps it | Matches ITCH semantics exactly, so a real-ITCH replay later is correct. | — |
| **Executions at the resting order's price** | Standard price-time matching. | — |

### Order id → pool index

`IdMap` (`include/lob/id_map.hpp`) is a flat open-addressing table with linear probing and backward-shift erase, sized at construction to at most 50 % load, so it never rehashes and never accumulates tombstones. It replaced `std::unordered_map`, which the baseline flamegraph showed as the largest cost outside setup (one heap node per order).

- **Hashing is `id & mask`.** The first attempt used Fibonacci hashing and was a measured *regression* (optimization 1a in [benchmarks.md](benchmarks.md#results-per-step)): near-sequential ids got scattered across a 32 MB table and almost every lookup missed cache. Low-bit hashing keeps recently used ids in neighbouring slots.
- **Ceiling:** the speed depends on ids being near-sequential (true for this generator and for real ITCH order reference numbers). Random or adversarial ids, such as a power-of-two stride, would form long probe chains. Lookups stay correct either way (tested with random ids); only speed changes.
- `add` still probes twice (`contains`, then `insert`). Not changed after measuring, because that would change the measured code.

### Level stores

| | `MapLevels` | `ArrayLevels` |
|---|---|---|
| Structure | Two `std::map<Price, Level>` (bids descending) | One flat vector of levels per side over a fixed price band, index = price − min |
| Best price | `begin()` | Cursor per side |
| Next best after a level empties | Next tree node | Per-side bitmap of non-empty levels, scanned 64 ticks per word with `clz`/`ctz` |
| Prices outside the band | Accepted (no band) | **Rejected and counted**, never clamped |
| Weak case | Pointer-chasing tree nodes; worse when levels are spread out (wide profile) | Memory proportional to the band, not to the orders; a sweep that empties a side scans to the band edge |

- The bitmap (optimization 2) fixed the array store's worst case: `BM_SweepThreeLevels<ArrayLevels>` went from 3.1–5.6 µs to 92–163 ns in the micro-benchmark (state A / state B protocol chains). It made **no measurable difference on the replay feeds**, which rarely empty a side ([benchmarks.md](benchmarks.md#step-2-and-a-change-in-measurement-conditions)). It is still a linear walk over 64-tick words (313 words for the 20 000-tick band); a second summary level would make it O(1).
- Pre-registered target 3 (array ≥ 2× map at p99, narrow profile) was **missed at every step in both power states**. Likely because the narrow profile keeps orders dense near the touch, where `std::map` stays cheap (a hypothesis; not measured). On the wide profile (no target) the ratio is larger.

## Pipeline: feed thread → SPSC → book thread

`include/lob/spsc.hpp`, `include/lob/pipeline.hpp`.

- **Bounded ring, power-of-two capacity** (2¹⁶ in the benchmark): the slot index is a mask. Indices grow without wrapping, so used slots = tail − head with no full/empty ambiguity.
- **Producer- and consumer-owned fields on separate 64-byte cache lines**, so the two threads do not false-share.
- **Cached indices.** Each side keeps a private copy of the other side's index and re-reads the shared atomic only when its copy says full or empty. In steady state most operations touch no cache line the other core owns.
- **Memory ordering:** release when publishing an index, acquire when observing it. A popped slot is therefore fully written. No sequentially consistent operations, no locks. A TSan job in CI runs the SPSC and pipeline tests.
- **Batched publication** (optimization 3, `kBatch = 64` for capacity ≥ 256): each side stores its index to the shared atomic once per 64 operations, or when it would otherwise stall. This was the one large measured effect: queue-only throughput ×3.3 in both power states. **The cost is latency:** up to 63 pushed messages are invisible to the consumer until a batch fills or the producer calls `flush()`. Queue latency was **not measured**. A live feed would flush whenever it runs out of input (for example after each socket read).
- **Busy-spin on full/empty.** Lowest wake-up latency; burns a core per thread. No blocking or back-off.
- **Pinning:** `pthread_setaffinity_np`, feed thread on CPU 2 and book thread on CPU 4 in the benchmarks; in commits after the measured `826a3ff`, failing to pin aborts, so a run that claims pinning never runs unpinned; the measured runs did not check the return value (CPUs 2 and 4 exist on the 14-vCPU machine). Under WSL2 the vCPU itself can still move on the host, and the hybrid Core Ultra 5 225H's core types behind each vCPU are not visible.
- The comparison queue is `std::mutex` + `std::queue` behind the same interface.

## Measuring

- **Per-message latency:** `std::chrono::steady_clock` around each `apply`, one sample per message, percentiles with `nth_element`. The **timer's own overhead is measured and reported, not subtracted** (16–32 ns on this machine depending on power state, a large share of the 36–55 ns final p50).
- **Batch cross-check:** the same preloaded run is timed once with no per-message timer; total time / messages = mean ns per message, reported beside the percentiles so the reader can see the timer is not inventing or hiding latency.
- **Preloaded input:** the whole feed is read and decoded into memory before timing, so disk I/O and decoding are excluded from latency (decode is included in the pipeline throughput figures).
- **Protocol:** 1 discarded warm-up, 5 measured runs, median reported with min–max, never best-of-N. Targets were committed before the code. Every protocol results directory records CPU, ISA flags, kernel, compiler, flags, commit, dirty flag, message count, run count and the Windows power state (earlier directories predate the power fields).
- **Why power states:** under WSL2 the CPU speed follows the Windows power source and mode. An unrecorded change between two runs once halved every figure, including ones the code change could not touch. The final tables were re-measured as a full chain in two predefined states (AC / Best performance and battery / Balanced) and both are reported ([benchmarks.md](benchmarks.md#measurement-protocol)).
- **Spread:** on identical code the median p99 and queue throughput still move between runs; per-step p99 differences under about 15 ns, and throughput differences up to ~30 % in the battery state, are not attributed to code changes.
- **Limits of this machine:** WSL2 timing is noisier than bare-metal Linux. `perf` under WSL2 has no hardware counters, so profiling uses `cpu-clock` sampling only (`scripts/flamegraph.sh`). Benchmark builds use `-march=native`; CI and test builds are generic.

## Market-making simulator

`include/lob/mm.hpp`, run from `tools/mmsim.cpp` or Python (`lobpy.run_mm`).

- **Quotes rest in the real book.** The market maker's orders are ordinary resting orders (ids from 2⁶² up, far from feed ids). They fill only when replayed flow reaches them in FIFO order, so queue position is real. The textbook alternative, Poisson fills with intensity A·e^(−kδ), never touches a book and makes adverse selection zero by construction, so it was rejected.
- **Single-threaded and deterministic.** The pipeline exists for latency; the simulator applies the feed in one thread so a seed gives the same result every time (tested).
- **The market maker never sees the fair value.** It quotes around the mid of the book *excluding its own orders*: it knows its resting price and quantity, and skips a level whose quantity is only its own.
- **Avellaneda–Stoikov:** reservation price r = s − q·γ·σ²·τ, half-spread δ = γσ²τ/2 + ln(1 + γ/k)/γ.
  - σ: realized volatility of the ex-MM mid over the last 1000 changes, kept as exact integer sums of 2×mid differences.
  - τ: a constant horizon of 1000 messages, not a session countdown.
  - q: inventory **in lots of the quote size**. In raw shares the skew term would be about 1000 ticks at the inventory limit.
  - γ = 0.1, k = 1.5 are **not fitted** to the flow.
- **Quoting rules:** post-only (bid clamped to at most ex-MM ask − 1, ask to at least ex-MM bid + 1); when a requote would cross the market maker's own stale quote, the side that clears the way moves first, so it never trades with itself (tested on a hand-built feed); quotes are pulled while the book has no non-MM order on one side; a side is not quoted when a fill there could take |inventory| past the limit (±1000 shares).
- **Baseline:** a fixed-spread quoter at s ± h ticks with the same size and limit. The default h = 2 fills too rarely on this feed to compare; the notebook uses h = 1, **a choice made after seeing that**.
- **Caveats:** the replayed flow does not react to the quotes (no market impact beyond queue displacement); no fees or rebates; one instrument; synthetic flow whose informed share is a generator parameter.

### PnL decomposition

All in exact int64, ticks × shares, signed quantity (buy +), against a reference price ref_t (the generator's fair value; the notebook also uses the ex-MM mid, which is what a real feed would offer):

- total = cash + q_final · ref_final, from cash and final inventory alone.
- spread capture = Σ over fills of q · (ref at fill − fill price).
- inventory leg = Σ over messages of q_(t−1) · (ref_t − ref_(t−1)).
- **spread + inventory = total exactly** (summation by parts). Both sides are computed separately, so the test checks something.
- adverse selection = Σ over fills of q · (ref_(t+h) − ref at fill), h = 1000 messages, truncated at the end of the run; residual inventory = inventory leg − adverse. Markout windows overlap, so that split is approximate.

What the notebook found, briefly (numbers and per-seed tables in `notebooks/mm_pnl.ipynb`):
- Adverse selection depends on how much flow is informed. At the generator's default informed share (10 %) it is **not distinguishable from noise** across 5 seeds; from 25 % up it is negative for every seed and strategy. Neither strategy detects or reacts to informed flow.
- Avellaneda–Stoikov's measured advantage is **inventory control**, not profit: the fixed ±1 quoter had the higher total on seed 42 because of a directional inventory position, and its residual inventory leg swings widely in sign across seeds while Avellaneda–Stoikov's stays small.

## Not built (v1)

Real ITCH replay (book-building), a replay viewer, multiple instruments, networking, FIX, persistence, self-trade prevention for feed orders, fees, hidden orders, auctions, kernel bypass, huge pages, custom allocators beyond the order pool, Windows builds.
