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

### Baseline (before any optimization)

Reproduce: this table came from `scripts/run_bench.sh baseline` at `041beb4`, before latency pinning was added. The script now builds whatever tree it runs in, so to measure this code again use a clean worktree: `SRC=<worktree at 041beb4> scripts/run_bench.sh <label>`. The final tables come from `scripts/run_chain.sh ac|battery` (see Measurement protocol).
WSL2 timing is noisier than bare-metal Linux; compare medians, and expect run-to-run spread like the min–max shown.
The Ubuntu `libbenchmark` package reports itself as a DEBUG build; only `micro.json` uses it, and no target depends on it.

<!-- generated by scripts/make_table.py from bench/results/2026-12-10-baseline -->
**Environment:** Intel(R) Core(TM) Ultra 5 225H, 14 logical CPUs, ISA: avx avx2 avx_vnni bmi1 bmi2 fma sse4_1 sse4_2; kernel 6.6.87.2-microsoft-standard-WSL2 (WSL2); g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0; `-O3 -DNDEBUG -Wall -Wextra -Wpedantic -march=native`; commit `041beb4`; 5 measured runs after 1 warm-up, median reported (min–max in brackets), never best-of-N.

**Feeds** (synthetic ITCH-5.0-format order-entry stream, frozen spec):

| Profile | Messages | Max live orders | Add | Delete | X | U | Market | IOC |
|---|---|---|---|---|---|---|---|---|
| narrow (seed 42) | 5,000,000 | 1,619 | 50.0% | 25.0% | 10.0% | 5.0% | 5.0% | 5.0% |
| wide (seed 43) | 5,000,000 | 5,001 | 44.4% | 30.6% | 10.0% | 5.0% | 5.0% | 5.0% |

**Per-message latency, book only, single thread** (ns; `steady_clock` around each message):

| Profile | Store | p50 | p99 | p99.9 | Batch mean (no per-msg timer) | Timer overhead | Rejects |
|---|---|---|---|---|---|---|---|
| narrow | array | 79 (78–83) | 206 (201–229) | 421 (408–452) | 55.4 (53.5–62.9) | 30 | 0 |
| narrow | map | 97 (96–108) | 295 (273–325) | 526 (486–559) | 77.3 (73.8–93.6) | 32 | 0 |
| wide | array | 101 (95–103) | 306 (289–360) | 546 (509–620) | 69.2 (64.1–75.8) | 27 | 0 |
| wide | map | 187 (180–210) | 554 (549–629) | 1136 (1060–1170) | 175.1 (171.5–187.9) | 27 | 0 |

map p99 / array p99: narrow **1.43×**, wide **1.81×**.

**Pipeline throughput, narrow feed** (feed thread decodes and pushes; other thread pops, and applies when a book is attached):

| Queue | Book | Msgs/s (millions) |
|---|---|---|
| spsc | none | 11.37 (11.16–12.29) |
| spsc | array | 7.35 (7.18–7.68) |
| mutex | none | 5.20 (4.71–6.20) |
| mutex | array | 2.39 (2.29–2.57) |

**Pre-registered targets** (narrow profile):

| Target | Measured (median) | Met |
|---|---|---|
| 1. Array p50 ≤ 100 ns | 79 ns | ✅ |
| 2. Array p99 ≤ 1 µs | 206 ns | ✅ |
| 3. Array ≥ 2× map at p99 | 1.43× | ❌ missed |
| 4. SPSC ≥ 20M msgs/s | 11.37M | ❌ missed |
| 5. End-to-end ≥ 5M msgs/s | 7.35M | ✅ |

Notes:
- Target 3 was missed: the narrow profile keeps the touch dense, so `std::map` lookups stay cheap; the array store's advantage grows on the wide profile.
- Target 4 was missed in this run. *Corrected after the protocol runs:* this note first blamed ITCH decoding on the feed thread. That was wrong: with the same decode, the state-A baseline reached 21.70M and step 3 reached 74.12M. The miss came from the machine state (see Measurement protocol).
- Flamegraph of the **baseline** code (`docs/img/flamegraph-baseline.svg`, perf `cpu-clock` only; the `std::unordered_map` it shows has since been replaced; `docs/img/flamegraph.svg` is the current code, its title names the commit): outside one-off setup (file read + decode), the order-id `std::unordered_map` (`erase`/`find`/`emplace` plus node `malloc`/`free`) is the largest cost; the book's own matching code is a few percent.
- Micro-benchmark `BM_SweepThreeLevels<ArrayLevels>` (median 5.3 µs vs 0.22 µs for the map store, `micro.json`) exposes the array store's weak case: when a sweep empties a side, finding the next best price scans every empty tick to the band edge.

## Optimization log

### Declared before the first optimization commit

The list below was committed after the baseline and before any optimization code. Each attempt is one commit, benchmarked with `scripts/run_bench.sh` from a clean tree, and gets its own row (kept or reverted). **The final reported numbers are whatever this list produces**, whether targets 3 and 4 end up met or missed. Anything added later is logged as "added after baseline" with the reason. The map/array differential tests must pass after every step.

| # | Planned change | Scope | Targets it can move |
|---|---|---|---|
| 1 | Replace the order-id `std::unordered_map` with a flat open-addressing table (linear probing, no rehash, backward-shift erase), and look each id up once per operation | Shared code: both stores, same commit | 1, 2, 5; also 3, because it removes a cost both stores share: the ratio can rise without the map store getting slower |
| 2 | Array store: track non-empty levels in a bitmap so the next best price is found with bit scans instead of walking empty ticks | `ArrayLevels` only | 1, 2, 3, 5. Array-only design fix: it changes the comparison in the array store's favour |
| 3 | SPSC: publish and consume in batches (one index store per batch instead of per message) | Queue only | 4, 5 |

Target 4 stays as pre-registered: feed thread → book thread with no book, ITCH decode included. A decode-free queue-only figure may be reported as an extra, clearly labelled number, but never used to mark target 4 as met.

### Results per step

Medians of 5 runs after 1 warm-up, from `bench/results/<date>-<label>/` (rendered tables: `python3 scripts/make_table.py <dir>`). Latency in ns, throughput in M msgs/s, narrow profile unless noted. WSL2 run-to-run spread is real: the same baseline code measured 2.05× (dirty-tree run, discarded) and 1.81× (clean run) for the wide-profile ratio, so differences of ~10% between steps are within noise.

| Step | Code commit | Results dir | Array p50 | Array p99 | Map p99 | Map/array p99 (narrow / wide) | Array batch mean | SPSC, no book | End-to-end | Outcome |
|---|---|---|---|---|---|---|---|---|---|---|
| Baseline | `041beb4` | `2026-12-10-baseline` | 79 | 206 | 295 | 1.43× / 1.81× | 55.4 | 11.37 | 7.35 | — |
| 1a: flat id table, Fibonacci hashing | `3a9792f` | `2026-12-10-opt-1` | 408 | 680 | 732 | 1.08× / 1.11× | 124.7 | 11.00 | 2.71 | **Regression**, replaced by 1b. Hashing spread near-sequential ids over a 32 MB table, so almost every lookup missed cache. |
| 1b: same table, low-bit hashing | `9119217` | `2026-12-10-opt-1b` | 59 | 189 | 329 | 1.74× / 1.65× | 41.3 | 12.65 | 7.64 | Kept. Faster for the array store on every latency figure. The map store's p99 is slightly worse (295 → 329; its p50 improved 97 → 79). The ratio rises partly because shared id-lookup overhead was removed. |

Notes on 1b:
- **The ratio change reflects both stores moving:** after 1b, map p99 rose 295 → 329 ns (all 5 runs, 322–343, sit above the baseline runs, 273–325) while array p99 fell 206 → 189 ns. So 1.74× is partly "map got slower", not only "shared overhead removed".
- **Likely cause of the map regression (checked, not proven):** the flat id table is sized for the whole pool (2²¹ slots, 32 MB) where `std::unordered_map` used an 8 MB bucket array, so the map store's tree nodes compete with more memory for cache, while the array store is compact. A quick check shrank the pool and the table together to 2¹⁴ entries: map p99 dropped and array p99 did not. That run was not committed, so its numbers are not quoted here, and it does not isolate the table alone. Cause not established. The benchmark pool size was left at 2²⁰: changing it would be tuning.
- **The low-bit hash depends on the id pattern.** It works because ids are near-sequential: the generator uses one shared counter, and real ITCH order reference numbers also increase through the day. Random or adversarial ids (for example a large power-of-two stride) would cluster into long probe chains and lose the gain. Lookups stay correct either way (`IdMap.MatchesUnorderedMapUnderChurn` uses random ids); only speed depends on the pattern.
- **Declared item 1 is only partly delivered.** It said "look each id up once per operation". `reduce` and `replace` lost their second lookup through `cancel()`, but `add` still probes twice (`contains`, then `insert`) and so do cancel and reduce (`find`, then `erase`). Not changed after measuring, because that would alter the measured code.

#### Step 2, and a change in measurement conditions

| Run | Code commit | Results dir | Array p50 | Array p99 | Map p99 | Map/array p99 (narrow / wide) | Timer overhead | SPSC, no book | End-to-end |
|---|---|---|---|---|---|---|---|---|---|
| 2: array bitmap | `712dac1` | `2026-12-10-opt-2` | 35 | 128 | 274 | 2.14× / 1.90× | 17 | 22.06 | 15.70 |
| 1b re-run, same session | `9119217` | `2026-12-10-rerun-1b` | 35 | 110 | 271 | 2.46× / 1.69× | 16 | 22.76 | 15.54 |
| 2 re-run, right after | `712dac1` | `2026-12-10-rerun-2` | 35 | 109 | 273 | 2.50× / 1.47× | 16 | 22.41 | 18.21 |

**The step-2 run is not a before/after.** Every figure roughly halved or doubled against step 1b, including ones step 2 cannot touch: the map store (p50 79 → 48 ns), the SPSC queue with no book, the mutex queue, and the timer's own overhead (33 → 17 ns). The machine got faster between runs. Under WSL2 the CPU speed follows the Windows power state (AC or battery, power plan), and the results did not record it, so the cause cannot be pinned down after the fact. Re-running 1b and 2 back to back in the same state shows **step 2 makes no measurable difference on the replay feeds**: they rarely empty a whole side, so the scan it replaces was rarely long. Its effect shows in the micro-benchmark built for that case: `BM_SweepThreeLevels<ArrayLevels>` 3.11 µs → 97 ns between the same-state re-runs (`rerun-1b` → `rerun-2`, `micro.json`); in the protocol chains 3.07 µs → 92 ns (state A) and 5.59 µs → 163 ns (state B). Kept as a correctness-of-design fix for the array store's worst case.

No target is claimed from these runs. From here on `run_bench.sh` records the Windows power state in `env.json`, and the full chain (baseline, 1b, 2, 3) is re-measured back to back in one recorded state for the final table. The timer-overhead figure works as a rough indicator of the state (~30 ns slow, ~16 ns fast on this machine).

#### Step 3

Code commit `826a3ff` (batched SPSC publication). Not measured on its own: it is measured only inside the protocol chains below, so it gets no separate before/after from a mixed-state run.

## Measurement protocol

*Added after baseline, because the condition change above was found.* Committed before any of the runs it governs. The final numbers are this protocol's output in **both** states below; neither state is picked after seeing the results.

**Two power states, defined in advance.** Each is checked from `env.json`, which `scripts/env_json.py` writes before any measuring:

| State | Power source (`windows_ac_power`) | Power plan (`windows_power_plan`) | Power mode, Settings > Power (`windows_power_mode`) |
|---|---|---|---|
| A | AC (`true`) | Balanced | Best performance |
| B | Battery (`false`) | Balanced | Balanced |

`EXPECT_POWER=ac|battery` makes the script abort before measuring if the power source is wrong. A results dir whose `env.json` does not match its state in all three fields is discarded and re-run, and the discard is noted here.

**Per state:**
1. Close other heavy programs (browsers with video, IDE indexing, builds, other WSL jobs). Run `wsl --shutdown`, then leave WSL idle for 2 minutes before the first build. Record `windows_cpu_load_pct_at_start` (one Windows sample at the start of each dir).
2. Measure the full chain back to back, in this order, with no other work in between:
   1. `041beb4` (baseline)
   2. `9119217` (1b)
   3. `712dac1` (2)
   4. `826a3ff` (3)
3. Build each commit from its own clean checkout: `git worktree add --detach ~/wt/<sha> <sha>` (made from WSL git, so WSL can read it), with its own build dir, measured as `SRC=~/wt/<sha> BUILD_DIR=~/build/wt-<sha> EXPECT_POWER=<ac|battery> scripts/run_bench.sh <state>-<step>`. `env.json` records the measured commit (`git_commit`, which must have `git_dirty: false`) and the harness commit (`harness_commit`: the scripts in this tree).
4. Pinning: the latency benchmark runs under `taskset -c 4`. The pipeline pins the feed thread to CPU 2 and the book thread to CPU 4. Each benchmark does 1 discarded warm-up, then 5 measured runs, and reports the median (min–max).
5. Every run regenerates the frozen feeds from the measured commit's `lobgen`. `feeds.sha256` must be identical across all dirs: the generator was not changed after `preregistration`.
6. If the state changes in the middle of a chain (unplugged, mode changed, sleep), the whole chain for that state is re-run.

**Reporting.** Every target is reported per state. If a target is met in A and missed in B, the README says exactly that. The README and resume wording name the state behind any number they quote.

**Earlier runs, for the record.**
- Baseline (`2026-12-10-baseline`), opt-1, opt-1b and opt-2 ran their latency benchmark unpinned (the pipeline benchmark pinned feed to CPU 2 and book to CPU 4 in every run), and their power state was not recorded.
- `rerun-1b` and `rerun-2` also predate the power fields. In addition, `rerun-1b`'s `env.json` has an empty `git_commit`: its worktree was made by Windows git, which WSL git cannot follow. The commit (`9119217`) is known only from this log.
- These dirs stay committed. They are the evidence that step 2 has about no effect on the replay feeds, and that the WSL2 machine state moves every figure.

**Same setup across the chain (checked before the runs).** `git diff 041beb4 <sha> -- CMakeLists.txt bench/*.cpp bench/*.hpp include/lob/gen.hpp tools/` is empty for 9119217, 712dac1 and 826a3ff (only committed results dirs differ under `bench/`). So every step builds with the same flags (Release `-O3 -DNDEBUG`, `LOB_NATIVE=ON` → `-march=native`, `-Wall -Wextra -Wpedantic`), the same benchmark drivers and the same generator. The only build-file change in the chain is `tests/CMakeLists.txt` adding `test_id_map.cpp`, which is not a benchmark target. Runs, warm-up, pinning and feed generation come from the current scripts, so they are identical for every step by construction. `feeds.sha256` confirms the feeds per dir.

## Final results (protocol output)

### State A: AC, Balanced plan, Best performance mode

Run 2026-12-11 (WSL clock shows 2026-12-10, UTC), `scripts/run_chain.sh ac`, harness `e1c64b2`. All four `env.json` files match state A in all three power fields, and every build is clean (`git_dirty: false`). `feeds.sha256` is identical in all four dirs. Windows CPU load at start of each dir: 11 / 30 / 25 / 14 %. No dirs were discarded. Rendered with `py -3.10 scripts/chain_table.py ac`. Medians of 5 runs after 1 warm-up; latency in ns.

| Step | Commit | Narrow array p50 / p99 | Narrow map p50 / p99 | Wide array p50 / p99 | Wide map p50 / p99 | Map/array p99, narrow / wide | SPSC no book | SPSC + book | Mutex no book | Mutex + book | Timer ns |
|---|---|---|---|---|---|---|---|---|---|---|---|
| baseline | `041beb4` | 47 / 109 | 58 / 182 | 58 / 190 | 111 / 365 | 1.67× / 1.92× | 21.70M | 13.25M | 9.34M | 4.16M | 16 |
| opt1b | `9119217` | 35 / 111 | 46 / 188 | 42 / 160 | 92 / 319 | 1.69× / 1.99× | 23.36M | 17.90M | 9.97M | 5.42M | 16 |
| opt2 | `712dac1` | 34 / 111 | 47 / 201 | 41 / 157 | 90 / 286 | 1.81× / 1.82× | 22.15M | 15.82M | 11.01M | 5.11M | 16 |
| opt3 | `826a3ff` | 36 / 124 | 46 / 185 | 41 / 125 | 91 / 289 | 1.49× / 2.31× | 74.12M | 19.64M | 9.76M | 5.48M | 16 |

| Target (narrow) | baseline | 1b | 2 | 3 (final) |
|---|---|---|---|---|
| 1. Array p50 ≤ 100 ns | ✅ 47 | ✅ 35 | ✅ 34 | ✅ 36 |
| 2. Array p99 ≤ 1 µs | ✅ 109 | ✅ 111 | ✅ 111 | ✅ 124 |
| 3. Array ≥ 2× map at p99 | ❌ 1.67× | ❌ 1.69× | ❌ 1.81× | ❌ 1.49× |
| 4. SPSC ≥ 20M msgs/s | ✅ 21.70M | ✅ 23.36M | ✅ 22.15M | ✅ 74.12M |
| 5. End-to-end ≥ 5M msgs/s | ✅ 13.25M | ✅ 17.90M | ✅ 15.82M | ✅ 19.64M |

What state A shows:
- **In this state the unoptimized baseline already meets targets 1, 2, 4 and 5.** The first baseline missed target 4 (11.37M) because of the slower machine state, not the code. The optimizations are not what made those targets pass in state A.
- **Target 3 is missed at every step.** Steps 2 and 3 share identical book code, yet their ratios are 1.81× and 1.49× (narrow) and 1.82× and 2.31× (wide). Run-to-run spread on unchanged code is therefore about ±0.3×, as large as any effect a step had on the ratio. Per-run narrow p99 (map / array): step 2 [206 204 201 195 196] / [99 122 114 111 106]; step 3 [188 185 185 194 182] / [124 140 124 132 100]. No step can be said to move target 3.
- **Step 1b** lowers array p50 (47 → 35) and map p50 (58 → 46) on the narrow feed, and wide array p99 (190 → 160). End-to-end rises 13.25 → 17.90M. Narrow p99 does not move beyond the spread.
- **Step 2** shows no effect on the replay feeds beyond the spread, as the earlier A/B found. Its effect is in `BM_SweepThreeLevels<ArrayLevels>` (`micro.json`).
- **The same spread applies to p99.** Array p99 went 111 → 124 ns at step 3, but step 3 changes only the queue, which the latency benchmark never uses. So that is noise on identical book code: per-run step 2 [99–122] vs step 3 [100–140]. Per-step p99 differences under about 15 ns are not attributable to a code change. Wherever p99 appears per step, it is shown as median (min–max).
- **Step 3** is the one large effect: SPSC with no book 22.15 → 74.12M msgs/s (×3.3). End-to-end 15.82 → 19.64M (about 51 ns/msg). What limits it is not measured: the book alone averages 20 ns/msg in the narrow latency batch run (`batch_mean_ns`, about 50M/s), so the book is not obviously the limit. Latency rows do not involve the queue; their changes in this row are spread.
- **Step 3's trade-off: batching costs latency.** Each side publishes its index once per 64 messages, so up to 63 pushed messages stay invisible to the book thread until a batch fills or the producer calls `flush()`. On a replay at full speed batches fill in nanoseconds, but on a slow or bursty live feed a message can wait for the batch. The harness measures queue throughput only: **queue latency was not measured**, before or after step 3. A live-feed design would flush whenever the producer runs out of input (for example after each socket read).
- Google Benchmark prints "Library was built as DEBUG" for Ubuntu's packaged `libbenchmark`. That affects the micro-benchmark harness's own overhead, not our code's build flags. It applies equally to every step and to the earlier runs.

### State B: battery, Balanced plan, Balanced mode

Run 2026-12-11 (WSL clock UTC), `scripts/run_chain.sh battery`, harness `e56a966`. All four `env.json` files match state B in all three power fields, and every build is clean. `feeds.sha256` is identical in all four dirs and to state A. Windows CPU load at start: 5 / 0 / 3 / 0 %. No dirs were discarded. Battery went 33 → 29 % (read by hand before and after; `env.json` records the charge only from `3de8d58` on), so battery saver (20 %) never engaged.

| Step | Commit | Narrow array p50 / p99 | Narrow map p50 / p99 | Wide array p50 / p99 | Wide map p50 / p99 | Map/array p99, narrow / wide | SPSC no book | SPSC + book | Mutex no book | Mutex + book | Timer ns |
|---|---|---|---|---|---|---|---|---|---|---|---|
| baseline | `041beb4` | 75 / 176 | 93 / 240 | 92 / 241 | 179 / 473 | 1.36× / 1.96× | 11.23M | 7.52M | 6.13M | 2.49M | 26 |
| opt1b | `9119217` | 61 / 182 | 74 / 246 | 69 / 246 | 181 / 531 | 1.35× / 2.16× | 14.57M | 10.42M | 5.93M | 3.67M | 32 |
| opt2 | `712dac1` | 55 / 170 | 80 / 256 | 66 / 211 | 146 / 442 | 1.51× / 2.09× | 13.10M | 10.22M | 5.99M | 3.48M | 26 |
| opt3 | `826a3ff` | 55 / 167 | 88 / 280 | 66 / 221 | 153 / 487 | 1.68× / 2.20× | 43.46M | 11.46M | 5.75M | 3.13M | 26 |

| Target (narrow) | baseline | 1b | 2 | 3 (final) |
|---|---|---|---|---|
| 1. Array p50 ≤ 100 ns | ✅ 75 | ✅ 61 | ✅ 55 | ✅ 55 |
| 2. Array p99 ≤ 1 µs | ✅ 176 | ✅ 182 | ✅ 170 | ✅ 167 |
| 3. Array ≥ 2× map at p99 | ❌ 1.36× | ❌ 1.35× | ❌ 1.51× | ❌ 1.68× |
| 4. SPSC ≥ 20M msgs/s | ❌ 11.23M | ❌ 14.57M | ❌ 13.10M | ✅ 43.46M |
| 5. End-to-end ≥ 5M msgs/s | ✅ 7.52M | ✅ 10.42M | ✅ 10.22M | ✅ 11.46M |

Per-run narrow p99, map / array: baseline [236 240 247 245 235] / [169 168 185 190 176]; 1b [245 243 246 248 257] / [186 182 163 184 178]; 2 [256 295 257 247 249] / [174 182 170 161 168]; 3 [294 289 251 280 254] / [161 160 167 198 167].

What state B shows:
- **Target 4 depends on the state.** In state A it is met at every step, including the baseline. In state B it is met only after step 3 (batched SPSC: 13.10 → 43.46M, ×3.3, the same factor as in state A).
- **Target 3 is missed at every step in both states** (narrow 1.35–1.68× here). Steps 2 and 3 share identical book code, yet narrow map p99 moved 256 → 280. The same spread as in state A.
- **Queue-only throughput also drifts on unchanged queue code.** Steps baseline → 1b → 2 do not touch the queue or decode, yet SPSC-no-book reads 11.23 / 14.57 / 13.10M. So per-step throughput differences of ~30 % in this state are not attributable. Only step 3's ×3.3 clearly is.
- **Step 1b** lowers narrow array p50 75 → 61 ns, and end-to-end rises 7.52 → 10.42M.
- **Targets 1, 2 and 5 are met at every step in both states.**

### Summary across states (final step, `826a3ff`)

| Target | State A (AC, Best performance) | State B (battery, Balanced) |
|---|---|---|
| 1. Array p50 ≤ 100 ns | ✅ 36 ns | ✅ 55 ns |
| 2. Array p99 ≤ 1 µs | ✅ 124 ns | ✅ 167 ns |
| 3. Array ≥ 2× map at p99 | ❌ 1.49× | ❌ 1.68× |
| 4. SPSC ≥ 20M msgs/s | ✅ 74.12M | ✅ 43.46M (missed before step 3) |
| 5. End-to-end ≥ 5M msgs/s | ✅ 19.64M | ✅ 11.46M |

- **Target 3 is defined on the narrow profile only.** Wide profile (no target): map/array p99 1.8–2.3× across states and steps. That is not a target result and is not reported as "array ≥ 2× faster".
- **Possible source of spread:** the Core Ultra 5 225H is a hybrid chip (P, E and LP-E cores). WSL2 does not show which kind of core vCPUs 2 and 4 map to, or whether the mapping changes between runs. Not measured.
- `micro.json` records the host name and the binary's path. `scripts/redact_results.py` blanks both in every committed results dir (commit `5d989d4`, which changes no measurement) and `run_bench.sh` runs it after each run.
