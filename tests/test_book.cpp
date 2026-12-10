#include <gtest/gtest.h>

#include <random>
#include <set>

#include "lob/array_levels.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"
#include "recording_listener.hpp"

using namespace lob;

namespace {

constexpr Side B = Side::Buy;
constexpr Side S = Side::Sell;

Event T(OrderId agg, OrderId rest, Side s, Price px, Qty q) { return {'T', agg, rest, s, px, q}; }
Event A(OrderId id) { return {'A', id}; }
Event C(OrderId id, Qty q) { return {'C', id, 0, B, 0, q}; }
Event R(OrderId id, RejectReason r) { return {'R', id, static_cast<OrderId>(r)}; }

template <class L>
struct BookTest : ::testing::Test {
  RecordingListener rec;
  OrderBook<L, RecordingListener> book{rec, 1024, 0, 20000};
};

using Stores = ::testing::Types<MapLevels, ArrayLevels>;
TYPED_TEST_SUITE(BookTest, Stores);

}  // namespace

// ---- Task 1.1: limit add / cancel / price-time priority

TYPED_TEST(BookTest, RestsNonCrossingLimit) {
  this->book.add(1, B, 100, 10);
  EXPECT_EQ(this->book.bestBid(), 100);
  EXPECT_EQ(this->book.bestAsk(), std::nullopt);
  EXPECT_EQ(this->rec.events, std::vector<Event>{A(1)});
}

TYPED_TEST(BookTest, PriceTimePriority) {
  this->book.add(1, S, 101, 10);
  this->book.add(2, S, 101, 10);
  this->book.add(3, S, 100, 10);
  this->rec.events.clear();
  this->book.add(4, B, 101, 25);
  EXPECT_EQ(this->rec.trades(), (std::vector<Event>{T(4, 3, B, 100, 10), T(4, 1, B, 101, 10), T(4, 2, B, 101, 5)}));
  EXPECT_EQ(this->book.levelQty(S, 101), 5u);
  EXPECT_EQ(this->book.bestBid(), std::nullopt);  // fully filled, nothing rests
}

TYPED_TEST(BookTest, ExecutesAtRestingPrice) {
  this->book.add(1, S, 100, 10);
  this->book.add(2, B, 105, 10);
  EXPECT_EQ(this->rec.trades(), std::vector<Event>{T(2, 1, B, 100, 10)});
}

TYPED_TEST(BookTest, CancelRemoves) {
  this->book.add(1, B, 100, 10);
  EXPECT_TRUE(this->book.cancel(1));
  EXPECT_EQ(this->book.orderCount(), 0u);
  EXPECT_EQ(this->book.bestBid(), std::nullopt);
  EXPECT_FALSE(this->book.cancel(1));
  EXPECT_EQ(this->book.stats().unknownIds, 1u);
  EXPECT_EQ(this->rec.events, (std::vector<Event>{A(1), C(1, 10)}));
}

// ---- Task 1.2: market, IOC, sweeps

TYPED_TEST(BookTest, MarketSweepsLevels) {
  this->book.add(1, S, 100, 10);
  this->book.add(2, S, 101, 10);
  this->book.add(3, S, 102, 10);
  this->book.market(9, B, 25);
  EXPECT_EQ(this->rec.trades(), (std::vector<Event>{T(9, 1, B, 100, 10), T(9, 2, B, 101, 10), T(9, 3, B, 102, 5)}));
  EXPECT_EQ(this->book.bestAsk(), 102);
  EXPECT_EQ(this->book.levelQty(S, 102), 5u);
}

TYPED_TEST(BookTest, MarketOnEmptyBookCancels) {
  this->book.market(1, B, 10);
  EXPECT_EQ(this->rec.events, std::vector<Event>{C(1, 10)});
  EXPECT_EQ(this->book.orderCount(), 0u);
}

TYPED_TEST(BookTest, MarketRemainderCancelled) {
  this->book.add(1, S, 100, 10);
  this->book.market(2, B, 15);
  EXPECT_EQ(this->rec.events, (std::vector<Event>{A(1), T(2, 1, B, 100, 10), C(2, 5)}));
  EXPECT_EQ(this->book.orderCount(), 0u);
}

TYPED_TEST(BookTest, IocStopsAtLimit) {
  this->book.add(1, S, 100, 10);
  this->book.add(2, S, 102, 10);
  this->rec.events.clear();
  this->book.ioc(3, B, 101, 30);
  EXPECT_EQ(this->rec.events, (std::vector<Event>{T(3, 1, B, 100, 10), C(3, 20)}));
  EXPECT_EQ(this->book.bestBid(), std::nullopt);
  EXPECT_EQ(this->book.bestAsk(), 102);
}

TYPED_TEST(BookTest, SellSideMatchesHighestBidFirst) {
  this->book.add(1, B, 99, 10);
  this->book.add(2, B, 100, 10);
  this->book.market(3, S, 15);
  EXPECT_EQ(this->rec.trades(), (std::vector<Event>{T(3, 2, S, 100, 10), T(3, 1, S, 99, 5)}));
}

TYPED_TEST(BookTest, SellIocStopsAtLimitInclusive) {
  this->book.add(1, B, 101, 10);
  this->book.add(2, B, 100, 10);
  this->book.add(3, B, 99, 10);
  this->rec.events.clear();
  this->book.ioc(4, S, 100, 30);  // fills 101 and 100 (equal price crosses), stops before 99
  EXPECT_EQ(this->rec.events, (std::vector<Event>{T(4, 1, S, 101, 10), T(4, 2, S, 100, 10), C(4, 10)}));
  EXPECT_EQ(this->book.bestBid(), 99);
}

TYPED_TEST(BookTest, CancelMiddleAndTailKeepsFifo) {
  for (OrderId id = 1; id <= 4; ++id) this->book.add(id, S, 100, 10);
  EXPECT_TRUE(this->book.cancel(2));  // middle
  EXPECT_TRUE(this->book.cancel(4));  // tail
  EXPECT_EQ(this->book.levelQty(S, 100), 20u);
  this->book.add(5, S, 100, 10);      // appended after 3
  this->book.market(9, B, 30);
  EXPECT_EQ(this->rec.trades(), (std::vector<Event>{T(9, 1, B, 100, 10), T(9, 3, B, 100, 10), T(9, 5, B, 100, 10)}));
  EXPECT_EQ(this->book.orderCount(), 0u);
}

TYPED_TEST(BookTest, PartialFillLeavesRestingRemainder) {
  this->book.add(1, S, 100, 10);
  this->book.add(2, B, 100, 4);
  EXPECT_EQ(this->book.levelQty(S, 100), 6u);
  this->book.add(3, S, 100, 5);
  this->book.market(4, B, 6);  // order 1 keeps priority over order 3
  EXPECT_EQ(this->rec.trades().back(), T(4, 1, B, 100, 6));
}

// ---- Task 1.3: reduce, replace, rejects

TYPED_TEST(BookTest, ReduceKeepsPriority) {
  this->book.add(1, S, 101, 10);
  this->book.add(2, S, 101, 10);
  EXPECT_TRUE(this->book.reduce(1, 4));
  this->book.market(9, B, 6);
  EXPECT_EQ(this->rec.trades(), std::vector<Event>{T(9, 1, B, 101, 6)});
}

TYPED_TEST(BookTest, ReduceToZeroCancels) {
  this->book.add(1, S, 101, 10);
  EXPECT_TRUE(this->book.reduce(1, 10));
  EXPECT_EQ(this->book.orderCount(), 0u);
  EXPECT_EQ(this->rec.events.back(), C(1, 10));
}

TYPED_TEST(BookTest, ReplaceLosesPriorityAndRekeys) {
  this->book.add(1, S, 101, 10);
  this->book.add(2, S, 101, 10);
  EXPECT_TRUE(this->book.replace(1, 5, 101, 10));
  this->book.market(9, B, 10);
  EXPECT_EQ(this->rec.trades(), std::vector<Event>{T(9, 2, B, 101, 10)});
  EXPECT_FALSE(this->book.cancel(1));
  EXPECT_TRUE(this->book.cancel(5));
}

TYPED_TEST(BookTest, ReplaceWithSameIdLosesPriority) {
  this->book.add(1, S, 101, 10);
  this->book.add(2, S, 101, 10);
  EXPECT_TRUE(this->book.replace(1, 1, 101, 10));  // newId == oldId takes its own branch
  this->book.market(9, B, 10);
  EXPECT_EQ(this->rec.trades(), std::vector<Event>{T(9, 2, B, 101, 10)});
  EXPECT_TRUE(this->book.cancel(1));
  EXPECT_EQ(this->book.orderCount(), 0u);
}

TYPED_TEST(BookTest, DuplicateIdRejected) {
  this->book.add(1, B, 100, 10);
  this->book.add(1, B, 99, 10);
  EXPECT_EQ(this->rec.events.back(), R(1, RejectReason::DuplicateId));
  EXPECT_EQ(this->book.orderCount(), 1u);
  this->book.add(2, B, 98, 10);
  EXPECT_FALSE(this->book.replace(2, 1, 97, 10));
  EXPECT_EQ(this->rec.events.back(), R(1, RejectReason::DuplicateId));
  EXPECT_EQ(this->book.levelQty(B, 98), 10u);  // order 2 untouched
  EXPECT_EQ(this->book.stats().rejects, 2u);
}

TYPED_TEST(BookTest, ZeroQtyRejected) {
  this->book.add(1, B, 100, 0);
  this->book.market(2, B, 0);
  this->book.ioc(3, B, 100, 0);
  EXPECT_EQ(this->rec.events, (std::vector<Event>{R(1, RejectReason::ZeroQty), R(2, RejectReason::ZeroQty),
                                                  R(3, RejectReason::ZeroQty)}));
  this->book.add(4, B, 100, 10);
  EXPECT_FALSE(this->book.replace(4, 5, 100, 0));
  EXPECT_EQ(this->book.levelQty(B, 100), 10u);
  EXPECT_FALSE(this->book.reduce(4, 0));
  EXPECT_EQ(this->book.levelQty(B, 100), 10u);
}

TYPED_TEST(BookTest, PoolExhaustion) {
  RecordingListener rec;
  OrderBook<TypeParam, RecordingListener> small{rec, 2, 0, 20000};
  small.add(1, B, 100, 10);
  small.add(2, B, 101, 10);
  small.add(3, B, 102, 10);
  EXPECT_EQ(rec.events.back(), R(3, RejectReason::PoolFull));
  EXPECT_EQ(small.orderCount(), 2u);
  EXPECT_TRUE(small.cancel(1));
  small.add(3, B, 102, 10);
  EXPECT_EQ(rec.events.back(), A(3));
}

TYPED_TEST(BookTest, NextLevelAndDepth) {
  this->book.add(1, B, 100, 10);
  this->book.add(2, B, 98, 5);
  this->book.add(3, B, 98, 7);
  EXPECT_EQ(this->book.nextLevel(B, 100), 98);
  EXPECT_EQ(this->book.nextLevel(B, 98), std::nullopt);
  using D = std::vector<std::pair<Price, uint64_t>>;
  EXPECT_EQ(this->book.depth(B, 5), (D{{100, 10}, {98, 12}}));
  EXPECT_EQ(this->book.depth(B, 1), (D{{100, 10}}));
  EXPECT_EQ(this->book.depth(S, 5), D{});
}

TEST(ArrayBand, EdgesAndNegativePrices) {
  RecordingListener rec;
  OrderBook<ArrayLevels, RecordingListener> book{rec, 16, 0, 20000};
  book.add(1, Side::Buy, 0, 10);
  book.add(2, Side::Sell, 19999, 10);
  book.add(3, Side::Sell, 20000, 10);
  book.add(4, Side::Buy, -1, 10);
  EXPECT_EQ(book.orderCount(), 2u);
  EXPECT_EQ(book.stats().rejects, 2u);
  EXPECT_EQ(rec.events[2], R(3, RejectReason::OutOfBand));
  EXPECT_EQ(rec.events[3], R(4, RejectReason::OutOfBand));
  EXPECT_FALSE(book.replace(1, 5, 20000, 10));  // out-of-band replace leaves order 1 in place
  EXPECT_EQ(book.bestBid(), 0);
}

// The non-empty-level bitmap against std::set: bands that start below zero, are not
// a multiple of 64 wide, or straddle word boundaries; queries from outside the band.
TEST(ArrayBand, BitmapMatchesSetUnderChurn) {
  const std::pair<Price, Price> bands[] = {{0, 20000}, {-1000, 1000}, {5, 200}, {-64, 64}, {63, 129}};
  std::mt19937_64 rng(11);
  for (auto [lo, hi] : bands) {
    ArrayLevels lv(lo, hi);
    std::set<Price> ref[2];
    auto pick = [&](Price a, Price b) { return std::uniform_int_distribution<Price>(a, b)(rng); };
    for (int i = 0; i < 40000; ++i) {
      const Side s = rng() & 1 ? Side::Buy : Side::Sell;
      auto& r = ref[s == Side::Buy];
      const Price p = pick(lo, hi - 1);
      if (r.count(p)) {
        lv.erase(s, p);
        r.erase(p);
      } else {
        lv.getOrCreate(s, p).count = 1;
        r.insert(p);
      }
      const auto& bids = ref[1];
      const auto& asks = ref[0];
      ASSERT_EQ(lv.best(Side::Buy), bids.empty() ? std::nullopt : std::optional<Price>(*bids.rbegin())) << i;
      ASSERT_EQ(lv.best(Side::Sell), asks.empty() ? std::nullopt : std::optional<Price>(*asks.begin())) << i;
      const Price q = pick(lo - 70, hi + 70);  // may fall outside the band
      auto below = bids.lower_bound(q);
      std::optional<Price> wantBid = below == bids.begin() ? std::nullopt : std::optional<Price>(*std::prev(below));
      auto above = asks.upper_bound(q);
      std::optional<Price> wantAsk = above == asks.end() ? std::nullopt : std::optional<Price>(*above);
      ASSERT_EQ(lv.next(Side::Buy, q), wantBid) << "band [" << lo << "," << hi << ") q " << q;
      ASSERT_EQ(lv.next(Side::Sell, q), wantAsk) << "band [" << lo << "," << hi << ") q " << q;
    }
  }
}
