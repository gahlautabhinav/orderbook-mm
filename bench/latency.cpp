// lob_latency: per-message latency of the book alone (single thread).
//   lob_latency --feed data/narrow.itch --store array|map --band-max 20000 --runs 5 --out x.json
//
// The whole feed is decoded into memory first, so parsing and disk I/O are not
// timed. One warm-up run is discarded. Each measured run uses a fresh book and
// times every apply() with steady_clock. A batch run with no per-message timer
// gives total / n as a cross-check, and the timer's own overhead is measured
// and reported (not subtracted). --timed 0 skips the per-message runs (profiling).
#include <chrono>
#include <string>

#include "bench_util.hpp"
#include "lob/array_levels.hpp"
#include "lob/itch.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"

using namespace lob;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t kPool = 1 << 20;

struct RunStats { uint32_t p50, p90, p99, p999, max; };

template <class L>
struct Bench {
  const std::vector<Msg>& msgs;
  Price bandMax;
  uint64_t rejects = 0, unknownIds = 0;

  // Mean ns/msg over one fresh-book run with no per-message timer.
  double batchRun() {
    NullListener nl;
    OrderBook<L> book{nl, kPool, 0, bandMax};
    auto t0 = Clock::now();
    for (const auto& m : msgs) apply(book, m);
    auto t1 = Clock::now();
    rejects = book.stats().rejects;
    unknownIds = book.stats().unknownIds;
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(msgs.size());
  }

  RunStats timedRun(std::vector<uint32_t>& samples) {
    NullListener nl;
    OrderBook<L> book{nl, kPool, 0, bandMax};
    for (std::size_t i = 0; i < msgs.size(); ++i) {
      auto t0 = Clock::now();
      apply(book, msgs[i]);
      auto t1 = Clock::now();
      samples[i] = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    }
    using benchutil::percentile;
    return {percentile(samples, 0.5), percentile(samples, 0.9), percentile(samples, 0.99),
            percentile(samples, 0.999), *std::max_element(samples.begin(), samples.end())};
  }
};

uint32_t timerOverheadNs() {
  std::vector<uint32_t> d(1'000'000);
  for (auto& x : d) {
    auto a = Clock::now();
    auto b = Clock::now();
    x = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
  }
  return benchutil::median(d);
}

template <class L>
std::string run(const std::vector<Msg>& msgs, Price bandMax, int runs, bool timed) {
  Bench<L> b{msgs, bandMax};
  std::vector<uint32_t> samples(timed ? msgs.size() : 0);
  if (timed) b.timedRun(samples);  // warm-up, discarded
  else b.batchRun();
  std::vector<uint32_t> p50, p90, p99, p999, mx;
  for (int r = 0; timed && r < runs; ++r) {
    auto s = b.timedRun(samples);
    p50.push_back(s.p50); p90.push_back(s.p90); p99.push_back(s.p99); p999.push_back(s.p999); mx.push_back(s.max);
  }
  std::vector<double> batch;
  for (int r = 0; r < runs; ++r) batch.push_back(b.batchRun());
  using benchutil::jsonArray;
  return "\"p50_ns\": " + jsonArray(p50) + ", \"p90_ns\": " + jsonArray(p90) + ", \"p99_ns\": " + jsonArray(p99) +
         ", \"p999_ns\": " + jsonArray(p999) + ", \"max_ns\": " + jsonArray(mx) +
         ", \"batch_mean_ns\": " + jsonArray(batch) + ", \"rejects\": " + std::to_string(b.rejects) +
         ", \"unknown_ids\": " + std::to_string(b.unknownIds);
}

}  // namespace

int main(int argc, char** argv) {
  auto a = benchutil::args(argc, argv, {{"feed", "data/narrow.itch"}, {"store", "array"},
                                        {"band-max", "20000"}, {"runs", "5"}, {"timed", "1"}, {"out", "-"}});
  std::vector<Msg> msgs;
  {
    auto bytes = benchutil::readFile(a["feed"]);
    msgs = decodeAll(bytes);
  }
  const Price band = std::stoll(a["band-max"]);
  const int runs = std::stoi(a["runs"]);
  const bool timed = a["timed"] != "0";  // --timed 0: batch runs only (used for profiling)
  std::string body =
      a["store"] == "map" ? run<MapLevels>(msgs, band, runs, timed) : run<ArrayLevels>(msgs, band, runs, timed);
  benchutil::writeOut(a["out"], "{\"tool\": \"lob_latency\", \"store\": \"" + a["store"] + "\", \"feed\": \"" + a["feed"] +
                                    "\", \"n\": " + std::to_string(msgs.size()) + ", \"runs\": " + std::to_string(runs) +
                                    ", \"warmup_runs\": 1, \"band_max\": " + std::to_string(band) + ", \"timer_overhead_ns\": " +
                                    std::to_string(timerOverheadNs()) + ", " + body + "}\n");
}
