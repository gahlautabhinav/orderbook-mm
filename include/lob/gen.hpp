#pragma once

#include <algorithm>
#include <array>
#include <random>
#include <unordered_map>
#include <vector>

#include "lob/itch.hpp"
#include "lob/map_levels.hpp"
#include "lob/order_book.hpp"

namespace lob {

// Seeded synthetic order-entry generator. Every value below is frozen in
// docs/benchmarks.md (commit tagged `preregistration` plus the clarifications).
// Changing one is tuning and must be disclosed in the README with the commit.
enum class Profile { Narrow, Wide };

inline constexpr int64_t kStartFv = 10'000;
inline constexpr uint64_t kTargetDepth = 5'000;
inline constexpr uint64_t kLookAhead = 100;
inline constexpr uint64_t kTsStepNs = 100;

struct GenParams {
  Profile profile = Profile::Narrow;
  uint64_t seed = 42;
  uint64_t n = 5'000'000;
  double informed = 0.10;  // benchmarks always use this frozen default; only the notebook sweeps it
};

// realizedMix index: 0 Add, 1 Delete, 2 Reduce (X), 3 Replace (U), 4 Market, 5 IOC.
struct GenOutput {
  std::vector<uint8_t> bytes;  // length-prefixed ITCH frames
  std::vector<int64_t> fv;     // fair value after each message's step (the .fv sidecar)
  std::array<uint64_t, 6> realizedMix{};
  uint64_t maxLive = 0;
};

inline Price bandMax(Profile p) { return p == Profile::Narrow ? 20'000 : 65'536; }  // band min is 0

namespace detail {

// Tracks live orders (id -> remaining qty, side) from the generator's own book
// callbacks, so cancels always target live orders and depth is exact.
struct LiveTracker {
  struct Info { Qty qty; Side side; std::size_t pos; };
  std::unordered_map<OrderId, Info> info;
  std::vector<OrderId> live;
  OrderId pendingId = 0;
  Qty pendingQty = 0;
  Side pendingSide = Side::Buy;

  void drop(OrderId id, Qty q) {
    auto it = info.find(id);
    if (it == info.end()) return;
    if ((it->second.qty -= q) > 0) return;
    std::size_t pos = it->second.pos;
    live[pos] = live.back();
    info[live[pos]].pos = pos;
    live.pop_back();
    info.erase(id);
  }
  void onTrade(OrderId agg, OrderId rest, Side, Price, Qty q) {
    if (agg == pendingId) pendingQty -= q;
    drop(rest, q);
  }
  void onAccept(OrderId id) {
    info[id] = {pendingQty, pendingSide, live.size()};
    live.push_back(id);
  }
  void onCancel(OrderId id, Qty q) { drop(id, q); }
  void onReject(OrderId, RejectReason) {}
};

}  // namespace detail

inline GenOutput generate(const GenParams& gp) {
  const bool narrow = gp.profile == Profile::Narrow;
  GenOutput out;
  std::mt19937_64 rng(gp.seed);

  // 1. Fair-value path first: with prob p a step happens, direction +-1 equally likely.
  std::bernoulli_distribution step(narrow ? 0.01 : 0.1), coin(0.5);
  out.fv.resize(gp.n);
  int64_t v = kStartFv;
  for (auto& f : out.fv) {
    if (step(rng)) v += coin(rng) ? 1 : -1;
    f = v;
  }

  // 2. Messages.
  std::discrete_distribution<int> type({50, 25, 10, 5, 5, 5});
  std::geometric_distribution<int> offGeo(0.3), sizeGeo(0.5);
  std::uniform_int_distribution<int> offWide(1, 2000), ioK(0, 2);
  std::bernoulli_distribution informed(gp.informed);
  auto offset = [&]() -> Price { return narrow ? std::min(1 + offGeo(rng), 50) : offWide(rng); };
  auto size = [&]() -> Qty { return static_cast<Qty>(std::min(100 * (1 + sizeGeo(rng)), 1000)); };
  auto passivePx = [&](Side s, int64_t f) { Price o = offset(); return s == Side::Buy ? f - o : f + o; };

  detail::LiveTracker tr;
  OrderBook<MapLevels, detail::LiveTracker> book{tr, 1 << 16, 0, bandMax(gp.profile)};
  auto pickLive = [&] {
    return tr.live[std::uniform_int_distribution<std::size_t>(0, tr.live.size() - 1)(rng)];
  };

  out.bytes.reserve(gp.n * 34);
  uint8_t frame[kMaxFrame];
  OrderId nextId = 1;

  for (uint64_t t = 0; t < gp.n; ++t) {
    const int64_t f = out.fv[t];
    int k = type(rng);
    if (k == 0 && tr.live.size() > kTargetDepth) k = 1;          // depth rule: too deep -> delete
    if ((k == 1 || k == 2 || k == 3) && tr.live.empty()) k = 0;  // nothing live -> add

    Msg m;
    m.ts = t * kTsStepNs;
    switch (k) {
      case 0:
        m.type = MsgType::Add;
        m.side = coin(rng) ? Side::Buy : Side::Sell;
        m.price = passivePx(m.side, f);
        m.qty = size();
        m.id = nextId++;
        break;
      case 1:
        m.type = MsgType::Delete;
        m.id = pickLive();
        break;
      case 2: {
        m.type = MsgType::Reduce;
        m.id = pickLive();
        Qty q = tr.info[m.id].qty;
        Qty lots = q / 100;
        m.qty = lots <= 1 ? q : 100 * std::uniform_int_distribution<Qty>(1, lots - 1)(rng);
        break;
      }
      case 3:
        m.type = MsgType::Replace;
        m.id = pickLive();
        m.side = tr.info[m.id].side;  // not on the wire; the book keeps the side
        m.price = passivePx(m.side, f);
        m.qty = size();
        m.newId = nextId++;
        break;
      default: {  // 4 Market, 5 IOC
        m.type = k == 4 ? MsgType::Market : MsgType::Ioc;
        if (informed(rng)) {
          int64_t d = out.fv[std::min(t + kLookAhead, gp.n - 1)] - f;
          m.side = d > 0 ? Side::Buy : d < 0 ? Side::Sell : (coin(rng) ? Side::Buy : Side::Sell);
        } else {
          m.side = coin(rng) ? Side::Buy : Side::Sell;
        }
        if (k == 5) {
          Price j = ioK(rng);
          auto opp = m.side == Side::Buy ? book.bestAsk() : book.bestBid();
          if (m.side == Side::Buy) m.price = opp ? *opp + j : f + 2;
          else m.price = opp ? *opp - j : f - 2;
        }
        m.qty = size();
        m.id = nextId++;
        break;
      }
    }

    tr.pendingId = m.type == MsgType::Replace ? m.newId : m.id;
    tr.pendingQty = m.qty;
    tr.pendingSide = m.side;
    apply(book, m);
    out.bytes.insert(out.bytes.end(), frame, frame + encode(m, frame));
    ++out.realizedMix[static_cast<std::size_t>(k)];
    out.maxLive = std::max<uint64_t>(out.maxLive, tr.live.size());
  }
  return out;
}

}  // namespace lob
