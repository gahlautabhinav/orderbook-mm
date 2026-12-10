#include <gtest/gtest.h>

#include "lob/gen.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"

using namespace lob;

TEST(Gen, Deterministic) {
  auto a = generate({Profile::Narrow, 42, 50'000});
  auto b = generate({Profile::Narrow, 42, 50'000});
  EXPECT_EQ(a.bytes, b.bytes);
  EXPECT_EQ(a.fv, b.fv);
}

TEST(Gen, SeedChangesOutput) {
  EXPECT_NE(generate({Profile::Narrow, 42, 10'000}).bytes, generate({Profile::Narrow, 43, 10'000}).bytes);
}

TEST(Gen, FvLengthMatchesAndWalksByOneTick) {
  auto g = generate({Profile::Wide, 43, 50'000});
  ASSERT_EQ(g.fv.size(), 50'000u);
  EXPECT_EQ(decodeAll(g.bytes).size(), 50'000u);
  int64_t prev = 10'000;
  for (int64_t v : g.fv) {
    EXPECT_LE(std::abs(v - prev), 1);
    prev = v;
  }
}

TEST(Gen, DepthBounded) {
  auto g = generate({Profile::Narrow, 42, 200'000});
  EXPECT_LE(g.maxLive, kTargetDepth + 1);
  // Under the frozen mix the book settles near ~1k live orders, so D = 5 000 is a
  // ceiling, not a target that is reached. Depth is measured and reported, not tuned.
  EXPECT_GT(g.maxLive, 100u);
}

TEST(Gen, MixWithinTolerance) {
  auto g = generate({Profile::Narrow, 42, 200'000});
  const double n = 200'000;
  EXPECT_NEAR(g.realizedMix[4] / n, 0.05, 0.01);  // Market
  EXPECT_NEAR(g.realizedMix[5] / n, 0.05, 0.01);  // IOC
  uint64_t total = 0;
  for (auto c : g.realizedMix) total += c;
  EXPECT_EQ(total, 200'000u);
}

TEST(Gen, PricesAndSizesFollowSpec) {
  auto g = generate({Profile::Narrow, 42, 100'000});
  auto ms = decodeAll(g.bytes);
  for (std::size_t t = 0; t < ms.size(); ++t) {
    const Msg& m = ms[t];
    if (m.type == MsgType::Add) {
      Price off = m.side == Side::Buy ? g.fv[t] - m.price : m.price - g.fv[t];
      EXPECT_GE(off, 1);
      EXPECT_LE(off, 50);
    }
    if (m.type == MsgType::Add || m.type == MsgType::Market || m.type == MsgType::Ioc) {
      EXPECT_EQ(m.qty % 100, 0u);
      EXPECT_GE(m.qty, 100u);
      EXPECT_LE(m.qty, 1000u);
    }
    EXPECT_EQ(m.ts, t * 100);
  }
}

TEST(Gen, ReplayHasNoUnknownCancels) {
  auto g = generate({Profile::Narrow, 42, 200'000});
  NullListener nl;
  OrderBook<MapLevels> book{nl, 1 << 16, 0, bandMax(Profile::Narrow)};
  for (const auto& m : decodeAll(g.bytes)) apply(book, m);
  EXPECT_EQ(book.stats().unknownIds, 0u);
  EXPECT_EQ(book.stats().rejects, 0u);
}
