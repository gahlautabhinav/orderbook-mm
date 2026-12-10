#include <gtest/gtest.h>

#include <cstdlib>

#include "lob/gen.hpp"
#include "lob/mm.hpp"

using namespace lob;

namespace {

struct Feed {
  std::vector<Msg> msgs;
  std::vector<int64_t> fv;
};

Feed makeFeed(uint64_t n, double informed = 0.10) {
  auto g = generate({Profile::Narrow, 42, n, informed});
  return {decodeAll(g.bytes), g.fv};
}

MmParams params(Strategy s) {
  MmParams p;
  p.strategy = s;
  return p;
}

const Price kBand = bandMax(Profile::Narrow);

}  // namespace

TEST(Mm, PnlIdentityExact) {
  const Feed f = makeFeed(200'000);
  for (Strategy s : {Strategy::AvellanedaStoikov, Strategy::FixedSpread}) {
    const MmResult r = runMm(f.msgs, f.fv, kBand, params(s));
    EXPECT_GT(r.fills.size(), 50u) << "too few fills to test anything";
    EXPECT_EQ(r.spread + r.inventoryLeg, r.total);
    EXPECT_EQ(r.adverse + r.residualInventory, r.inventoryLeg);
  }
}

TEST(Mm, InventoryNeverExceedsQmax) {
  const Feed f = makeFeed(200'000);
  for (Strategy s : {Strategy::AvellanedaStoikov, Strategy::FixedSpread}) {
    MmParams p = params(s);
    p.qmax = 300;
    const MmResult r = runMm(f.msgs, f.fv, kBand, p);
    int64_t worst = 0;
    for (int64_t q : r.inventory) worst = std::max(worst, std::abs(q));
    EXPECT_LE(worst, 300);
    EXPECT_GT(worst, 0);
  }
}

TEST(Mm, NeverCrosses) {
  const Feed f = makeFeed(200'000);
  for (Strategy s : {Strategy::AvellanedaStoikov, Strategy::FixedSpread}) {
    MmParams p = params(s);
    const MmResult r = runMm(f.msgs, f.fv, kBand, p);
    EXPECT_EQ(r.mmAggressorTrades, 0u);
    p.fixedHalfSpread = 0;  // tightest quotes: still post-only, never against itself
    EXPECT_EQ(runMm(f.msgs, f.fv, kBand, p).mmAggressorTrades, 0u);
  }
}

TEST(Mm, Deterministic) {
  const Feed f = makeFeed(100'000);
  const MmResult a = runMm(f.msgs, f.fv, kBand, params(Strategy::AvellanedaStoikov));
  const MmResult b = runMm(f.msgs, f.fv, kBand, params(Strategy::AvellanedaStoikov));
  EXPECT_EQ(a.total, b.total);
  EXPECT_EQ(a.inventory, b.inventory);
  ASSERT_EQ(a.fills.size(), b.fills.size());
  for (std::size_t i = 0; i < a.fills.size(); ++i) {
    EXPECT_EQ(a.fills[i].seq, b.fills[i].seq);
    EXPECT_EQ(a.fills[i].px, b.fills[i].px);
    EXPECT_EQ(a.fills[i].qty, b.fills[i].qty);
  }
}

// Informed flow must show up as adverse selection. Checked across seeds 42-46 before this
// test was written: with the tightest fixed quotes (~8k fills per 500k messages), adverse
// per share at informed = 0.5 is negative for every seed (-0.046 to -0.110 ticks) and below
// the informed = 0 value for every seed. At the frozen 0.10 the sign flips between seeds
// (within noise), so the test uses 0.5 against 0. Wider quotes fill too rarely to measure.
TEST(Mm, InformedFlowCreatesAdverse) {
  auto adverse = [](double informed) {
    const Feed f = makeFeed(500'000, informed);
    MmParams p = params(Strategy::FixedSpread);
    p.fixedHalfSpread = 0;
    return runMm(f.msgs, f.fv, kBand, p).adverse;
  };
  const int64_t none = adverse(0.0), heavy = adverse(0.5);
  EXPECT_LT(heavy, 0);
  EXPECT_LT(heavy, none);
}

// MM bid joins behind a resting bid at the same price; a sell smaller than the resting
// order fills only the order ahead in the queue.
TEST(Mm, FillsOnlyByQueue) {
  auto run = [](Qty sell) {
    Msg bid{MsgType::Add, Side::Buy, 0, 1, 0, 100, 500};
    Msg ask{MsgType::Add, Side::Sell, 0, 2, 0, 104, 500};
    Msg mkt{MsgType::Market, Side::Sell, 0, 3, 0, 0, sell};
    std::vector<Msg> feed{bid, ask, mkt};
    std::vector<int64_t> fv{102, 102, 102};
    MmParams p;
    p.strategy = Strategy::FixedSpread;  // ex-MM mid 102, half-spread 2 -> MM bid 100, ask 104
    return runMm(feed, fv, kBand, p);
  };
  EXPECT_TRUE(run(300).fills.empty());
  const MmResult r = run(600);  // 500 ahead of the MM, then 100 of the MM's 100
  ASSERT_EQ(r.fills.size(), 1u);
  EXPECT_EQ(r.fills[0].side, Side::Buy);
  EXPECT_EQ(r.fills[0].px, 100);
  EXPECT_EQ(r.fills[0].qty, 100u);
  EXPECT_EQ(r.inventory.back(), 100);
}
