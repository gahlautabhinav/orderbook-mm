#include <gtest/gtest.h>

#include <memory>

#include "lob/array_levels.hpp"
#include "lob/gen.hpp"
#include "lob/pipeline.hpp"
#include "lob/spsc.hpp"

using namespace lob;

// Feed thread -> SPSC -> book thread must leave the book exactly as a direct
// single-threaded replay does.
TEST(Pipeline, DeliversAllAndMatchesDirectReplay) {
  auto g = generate({Profile::Narrow, 42, 100'000});
  NullListener nl;
  const Price hi = bandMax(Profile::Narrow);

  OrderBook<ArrayLevels> direct{nl, 1 << 16, 0, hi};
  for (const auto& m : decodeAll(g.bytes)) apply(direct, m);

  OrderBook<ArrayLevels> piped{nl, 1 << 16, 0, hi};
  auto q = std::make_unique<SpscQueue<Msg, 1024>>();
  auto r = runPipeline(std::span<const uint8_t>(g.bytes), *q, &piped, -1, -1);

  EXPECT_EQ(r.msgs, 100'000u);
  EXPECT_GT(r.seconds, 0.0);
  EXPECT_EQ(piped.orderCount(), direct.orderCount());
  EXPECT_EQ(piped.depth(Side::Buy, 50), direct.depth(Side::Buy, 50));
  EXPECT_EQ(piped.depth(Side::Sell, 50), direct.depth(Side::Sell, 50));
}

TEST(Pipeline, QueueOnlyCountsEveryMessage) {
  auto g = generate({Profile::Narrow, 42, 50'000});
  MutexQueue<Msg> q(1024);
  auto r = runPipeline<MutexQueue<Msg>, OrderBook<ArrayLevels>>(std::span<const uint8_t>(g.bytes), q, nullptr, -1, -1);
  EXPECT_EQ(r.msgs, 50'000u);
}
