// Google Benchmark micro-benches: the same operations on both level stores.
#include <benchmark/benchmark.h>

#include "lob/array_levels.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"

using namespace lob;

namespace {

// 1 000 resting orders per side, spread over 50 levels, so lookups are not trivial.
template <class L>
void seed(OrderBook<L>& b, OrderId& id) {
  for (int i = 0; i < 1000; ++i) {
    b.add(id++, Side::Buy, 9999 - i % 50, 100);
    b.add(id++, Side::Sell, 10001 + i % 50, 100);
  }
}

// Non-crossing limit add at a varying existing level, then cancel it.
template <class L>
void BM_AddCancel(benchmark::State& st) {
  NullListener nl;
  OrderBook<L> b{nl, 1 << 16, 0, 20000};
  OrderId id = 1;
  seed(b, id);
  int i = 0;
  for (auto _ : st) {
    b.add(id, Side::Buy, 9999 - (i++ % 50), 100);
    b.cancel(id++);
  }
}

// Three asks on three new levels above the book, swept by one market buy.
template <class L>
void BM_SweepThreeLevels(benchmark::State& st) {
  NullListener nl;
  OrderBook<L> b{nl, 1 << 16, 0, 20000};
  OrderId id = 1;
  for (int i = 0; i < 1000; ++i) b.add(id++, Side::Buy, 9999 - i % 50, 100);
  for (auto _ : st) {
    b.add(id++, Side::Sell, 10001, 100);
    b.add(id++, Side::Sell, 10002, 100);
    b.add(id++, Side::Sell, 10003, 100);
    b.market(id++, Side::Buy, 300);
  }
}

}  // namespace

BENCHMARK(BM_AddCancel<MapLevels>);
BENCHMARK(BM_AddCancel<ArrayLevels>);
BENCHMARK(BM_SweepThreeLevels<MapLevels>);
BENCHMARK(BM_SweepThreeLevels<ArrayLevels>);
BENCHMARK_MAIN();
