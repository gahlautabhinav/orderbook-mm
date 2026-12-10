// lob_pipeline: feed thread -> queue -> book thread throughput.
//   lob_pipeline --feed data/narrow.itch --queue spsc|mutex --book none|array --runs 5 --out x.json
// book=none measures the queue (feed thread decodes and pushes, other thread pops).
// One warm-up run is discarded; each run gets a fresh queue and book.
#include <memory>
#include <string>

#include "bench_util.hpp"
#include "lob/array_levels.hpp"
#include "lob/order_book.hpp"
#include "lob/pipeline.hpp"
#include "lob/spsc.hpp"

using namespace lob;

namespace {

constexpr std::size_t kCap = 1 << 16;

template <class Queue>
double once(std::span<const uint8_t> feed, bool withBook, Price band, int feedCpu, int bookCpu,
            std::unique_ptr<Queue> q) {
  NullListener nl;
  std::unique_ptr<OrderBook<ArrayLevels>> book;
  if (withBook) book = std::make_unique<OrderBook<ArrayLevels>>(nl, 1 << 20, 0, band);
  auto r = runPipeline(feed, *q, book.get(), feedCpu, bookCpu);
  return static_cast<double>(r.msgs) / r.seconds;
}

}  // namespace

int main(int argc, char** argv) {
  auto a = benchutil::args(argc, argv, {{"feed", "data/narrow.itch"}, {"queue", "spsc"}, {"book", "array"},
                                        {"band-max", "20000"}, {"runs", "5"}, {"feed-cpu", "2"},
                                        {"book-cpu", "4"}, {"out", "-"}});
  auto bytes = benchutil::readFile(a["feed"]);
  std::span<const uint8_t> feed(bytes);
  const bool withBook = a["book"] == "array";
  const Price band = std::stoll(a["band-max"]);
  const int runs = std::stoi(a["runs"]), fc = std::stoi(a["feed-cpu"]), bc = std::stoi(a["book-cpu"]);

  auto one = [&] {
    if (a["queue"] == "mutex") return once(feed, withBook, band, fc, bc, std::make_unique<MutexQueue<Msg>>(kCap));
    return once(feed, withBook, band, fc, bc, std::make_unique<SpscQueue<Msg, kCap>>());
  };
  one();  // warm-up, discarded
  std::vector<double> rates;
  for (int r = 0; r < runs; ++r) rates.push_back(one());

  uint64_t n = decodeAll(feed).size();
  benchutil::writeOut(a["out"], "{\"tool\": \"lob_pipeline\", \"queue\": \"" + a["queue"] + "\", \"book\": \"" + a["book"] +
                                    "\", \"feed\": \"" + a["feed"] + "\", \"n\": " + std::to_string(n) +
                                    ", \"runs\": " + std::to_string(runs) + ", \"warmup_runs\": 1, \"feed_cpu\": " +
                                    std::to_string(fc) + ", \"book_cpu\": " + std::to_string(bc) +
                                    ", \"queue_capacity\": " + std::to_string(kCap) +
                                    ", \"msgs_per_sec\": " + benchutil::jsonArray(rates) + "}\n");
}
