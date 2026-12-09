#include <gtest/gtest.h>

#include <random>

#include "lob/array_levels.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"
#include "recording_listener.hpp"

using namespace lob;

// Same seeded random op stream into both level stores: every callback and the
// top-50 depth on both sides must match exactly.
TEST(Differential, MapEqualsArray) {
  constexpr std::size_t kPool = 1 << 18;
  RecordingListener rm, ra;
  OrderBook<MapLevels, RecordingListener> mb{rm, kPool, 0, 20000};
  OrderBook<ArrayLevels, RecordingListener> ab{ra, kPool, 0, 20000};

  std::mt19937_64 rng(7);
  std::discrete_distribution<int> op({50, 20, 10, 10, 5, 5});  // add cancel reduce replace market ioc
  std::uniform_int_distribution<Price> px(9950, 10050);  // inside [9 000, 11 000), crosses often
  std::uniform_int_distribution<Qty> qty(1, 500);
  std::bernoulli_distribution buy(0.5);

  std::vector<OrderId> ids;  // every id ever added; cancels pick recent ones (some already gone)
  OrderId nextId = 1;
  auto pickId = [&] {
    std::size_t lo = ids.size() > 2000 ? ids.size() - 2000 : 0;
    return ids[std::uniform_int_distribution<std::size_t>(lo, ids.size() - 1)(rng)];
  };

  for (int i = 0; i < 200'000; ++i) {
    int o = op(rng);
    if (ids.empty()) o = 0;
    Side s = buy(rng) ? Side::Buy : Side::Sell;
    Price p = px(rng);
    Qty q = qty(rng);
    switch (o) {
      case 0: ids.push_back(nextId); mb.add(nextId, s, p, q); ab.add(nextId, s, p, q); ++nextId; break;
      case 1: { OrderId id = pickId(); mb.cancel(id); ab.cancel(id); break; }
      case 2: { OrderId id = pickId(); mb.reduce(id, q); ab.reduce(id, q); break; }
      case 3: {
        OrderId id = pickId();
        ids.push_back(nextId);
        mb.replace(id, nextId, p, q); ab.replace(id, nextId, p, q);
        ++nextId;
        break;
      }
      case 4: mb.market(nextId, s, q); ab.market(nextId, s, q); ++nextId; break;
      case 5: mb.ioc(nextId, s, p, q); ab.ioc(nextId, s, p, q); ++nextId; break;
    }
    if (i % 10'000 == 0) {
      ASSERT_EQ(mb.depth(Side::Buy, 50), ab.depth(Side::Buy, 50)) << "op " << i;
      ASSERT_EQ(mb.depth(Side::Sell, 50), ab.depth(Side::Sell, 50)) << "op " << i;
    }
  }
  ASSERT_EQ(rm.events.size(), ra.events.size());
  EXPECT_TRUE(rm.events == ra.events);
  EXPECT_EQ(mb.orderCount(), ab.orderCount());
  EXPECT_EQ(mb.stats().unknownIds, ab.stats().unknownIds);
  EXPECT_EQ(mb.stats().rejects, ab.stats().rejects);
  EXPECT_GT(rm.trades().size(), 10'000u);  // the stream really exercises matching
}
