#pragma once

// Market-making simulator: one market maker quoting into the real order book while a
// recorded feed is replayed. Single-threaded and deterministic. Fills happen only through
// real matching against the MM's resting orders, so queue position is real. The replayed
// flow does not react to the MM's quotes (no market impact beyond queue displacement).
//
// Strategies:
//   Avellaneda-Stoikov: r = s - q*gamma*sigma^2*tau, delta = gamma*sigma^2*tau/2 + ln(1 + gamma/k)/gamma
//   FixedSpread:        symmetric quotes at s -/+ fixedHalfSpread ticks (bid rounded down, ask
//                       up; at 0 with a whole-tick mid the bid sits on the mid and the ask one
//                       tick above, so that quoter is centred half a tick high)
// s = mid of the book EXCLUDING the MM's own orders (the MM never sees the generator's fair
// value). Units: prices in ticks, sigma in ticks per message, tau in messages (a constant
// horizon, not a session countdown), q in lots of quoteSize (in raw shares the skew term
// would be ~1000 ticks at qmax).
//
// PnL against a reference price ref_t (the generator's hidden fair value, one per message),
// with signed fill qty (buy +), all exact int64 in ticks x shares:
//   total      = cash + q_final * ref_final                 (from cash and inventory alone)
//   spread     = sum over fills of q_signed * (ref_at_fill - fill_px)
//   inventory  = sum over messages of q_{t-1} * (ref_t - ref_{t-1})
//   spread + inventory == total exactly (summation by parts; tested, not assumed).
//   adverse    = sum over fills of q_signed * (ref_{t+h} - ref_at_fill), h = markoutH
//                messages, truncated at the last message; residual = inventory - adverse.
//                Markout windows overlap, so that split is approximate.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "lob/array_levels.hpp"
#include "lob/itch.hpp"
#include "lob/order_book.hpp"

namespace lob {

enum class Strategy { AvellanedaStoikov, FixedSpread };

struct MmParams {
  Strategy strategy = Strategy::AvellanedaStoikov;
  double gamma = 0.1, k = 1.5;
  uint32_t volWindow = 1000;  // messages of ex-MM mid changes behind sigma
  double tau = 1000;          // constant horizon, in messages
  Qty quoteSize = 100;
  int64_t qmax = 1000;            // a side is not quoted if a full fill would make |q| > qmax
  int64_t fixedHalfSpread = 2;    // ticks, FixedSpread only
  uint32_t markoutH = 1000;       // messages
};

struct Fill {
  uint64_t seq;  // index of the feed message whose matching filled the MM
  Side side;     // the MM's side
  Price px;
  Qty qty;
  int64_t fvAtFill;
};

struct MmResult {
  std::vector<Fill> fills;
  std::vector<int64_t> inventory;  // after each message
  std::vector<int64_t> fv;         // reference price used, per message
  std::vector<int64_t> exMmMid2;   // 2 x ex-MM mid (half-ticks), carried over one-sided books
  int64_t total = 0, spread = 0, inventoryLeg = 0, adverse = 0, residualInventory = 0;
  uint64_t quotesSent = 0;          // new quotes + replaces
  uint64_t mmAggressorTrades = 0;   // must stay 0: quotes are post-only
};

inline constexpr OrderId kMmIdBase = 1ull << 62;

namespace detail {

struct MmQuote {
  OrderId id = 0;
  Price px = 0;
  Qty qty = 0;  // remaining; 0 = no live quote
};

struct MmListener {
  MmQuote quote[2];  // [Buy], [Sell]
  int64_t q = 0;
  int64_t cash = 0;
  uint64_t seq = 0;
  uint64_t aggressorTrades = 0;
  std::vector<Fill>* fills = nullptr;
  const std::vector<int64_t>* ref = nullptr;

  static int idx(Side s) { return s == Side::Buy ? 0 : 1; }

  void onTrade(OrderId agg, OrderId rest, Side aggSide, Price px, Qty qty) {
    if (agg >= kMmIdBase) ++aggressorTrades;
    if (rest < kMmIdBase) return;
    const Side mine = opposite(aggSide);
    MmQuote& mq = quote[idx(mine)];
    mq.qty -= qty;
    const int64_t signedQty = mine == Side::Buy ? int64_t(qty) : -int64_t(qty);
    q += signedQty;
    cash -= signedQty * px;
    fills->push_back({seq, mine, px, qty, (*ref)[seq]});
  }
  void onAccept(OrderId) {}
  void onCancel(OrderId, Qty) {}
  void onReject(OrderId, RejectReason) {}
};

// Best price of side s among non-MM orders: walk past levels holding only MM quantity.
template <class Book>
std::optional<Price> exMmBest(const Book& book, const MmListener& l, Side s) {
  const MmQuote& mq = l.quote[MmListener::idx(s)];
  auto p = s == Side::Buy ? book.bestBid() : book.bestAsk();
  while (p && mq.qty && *p == mq.px && book.levelQty(s, *p) == mq.qty) p = book.nextLevel(s, *p);
  return p;
}

}  // namespace detail

// Decomposes PnL for given fills / inventory path against ref (one value per message).
// Used by runMm with the fair value; the notebook reuses the formulas with the ex-MM mid.
inline void decompose(MmResult& r, const std::vector<int64_t>& ref, int64_t cash, uint32_t h) {
  const std::size_t n = ref.size();
  r.spread = r.adverse = r.inventoryLeg = 0;
  for (const Fill& f : r.fills) {
    const int64_t s = f.side == Side::Buy ? int64_t(f.qty) : -int64_t(f.qty);
    r.spread += s * (ref[f.seq] - f.px);
    r.adverse += s * (ref[std::min<std::size_t>(f.seq + h, n - 1)] - ref[f.seq]);
  }
  for (std::size_t t = 1; t < n; ++t) r.inventoryLeg += r.inventory[t - 1] * (ref[t] - ref[t - 1]);
  r.total = n ? cash + r.inventory[n - 1] * ref[n - 1] : 0;
  r.residualInventory = r.inventoryLeg - r.adverse;
}

// Reads a lobgen feed: <prefix>.itch (length-prefixed frames) and <prefix>.fv
// (little-endian int64 fair value per message). Throws if either is missing or they disagree.
struct FeedFile {
  std::vector<Msg> msgs;
  std::vector<int64_t> fv;
};
inline FeedFile loadFeed(const std::string& prefix) {
  auto read = [](const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    return std::vector<char>(std::istreambuf_iterator<char>(in), {});
  };
  const auto itch = read(prefix + ".itch"), fvRaw = read(prefix + ".fv");
  FeedFile f;
  f.msgs = decodeAll({reinterpret_cast<const uint8_t*>(itch.data()), itch.size()});
  f.fv.resize(fvRaw.size() / sizeof(int64_t));
  std::memcpy(f.fv.data(), fvRaw.data(), f.fv.size() * sizeof(int64_t));
  if (f.fv.size() != f.msgs.size()) throw std::runtime_error(prefix + ": .fv and .itch lengths differ");
  return f;
}

// Rejects parameters that would make the quotes undefined (gamma = 0 gives 0/0 = NaN, which
// would then be cast to a price) or the run meaningless. Throws std::invalid_argument.
inline void validate(const MmParams& p) {
  auto need = [](bool ok, const char* what) {
    if (!ok) throw std::invalid_argument(std::string("MmParams: ") + what);
  };
  need(std::isfinite(p.gamma) && p.gamma > 0, "gamma must be > 0");
  need(std::isfinite(p.k) && p.k > 0, "k must be > 0");
  need(std::isfinite(p.tau) && p.tau >= 0, "tau must be >= 0");
  need(p.volWindow >= 1 && p.volWindow <= (1u << 24), "vol_window must be in [1, 2^24]");
  need(p.quoteSize > 0, "quote_size must be > 0");
  need(p.qmax >= 0, "qmax must be >= 0");
  need(p.fixedHalfSpread >= 0, "fixed_half_spread must be >= 0");
}

inline MmResult runMm(std::span<const Msg> feed, std::span<const int64_t> fv, Price bandMax, const MmParams& p) {
  validate(p);
  if (feed.size() != fv.size()) throw std::invalid_argument("runMm: feed and fv lengths differ");
  MmResult r;
  r.fv.assign(fv.begin(), fv.end());
  r.inventory.resize(feed.size());
  r.exMmMid2.resize(feed.size());

  detail::MmListener l;
  l.fills = &r.fills;
  l.ref = &r.fv;
  OrderBook<ArrayLevels, detail::MmListener> book{l, 1 << 17, 0, bandMax};
  OrderId nextId = kMmIdBase;

  // Rolling sigma over the last volWindow changes of 2 x ex-MM mid, in exact integers.
  std::vector<int64_t> diffs(std::max<uint32_t>(p.volWindow, 1));
  std::size_t nDiffs = 0, head = 0;
  int64_t sum = 0, sumSq = 0, lastMid2 = 0;
  bool haveMid = false;
  std::size_t firstMid = feed.size();

  auto place = [&](Side s, std::optional<Price> want) {
    detail::MmQuote& mq = l.quote[detail::MmListener::idx(s)];
    if (!want) {
      if (mq.qty) book.cancel(mq.id), mq.qty = 0;
      return;
    }
    if (mq.qty && mq.px == *want) return;  // throttle: requote only on a >= 1 tick move
    const OrderId id = nextId++;
    if (mq.qty) book.replace(mq.id, id, *want, p.quoteSize);
    else book.add(id, s, *want, p.quoteSize);
    mq = {id, *want, p.quoteSize};
    ++r.quotesSent;
  };

  for (std::size_t t = 0; t < feed.size(); ++t) {
    l.seq = t;
    apply(book, feed[t]);
    r.inventory[t] = l.q;

    const auto bid = detail::exMmBest(book, l, Side::Buy), ask = detail::exMmBest(book, l, Side::Sell);
    if (!bid || !ask) {  // one-sided book: no mid to quote around; pull quotes
      r.exMmMid2[t] = lastMid2;
      place(Side::Buy, std::nullopt);
      place(Side::Sell, std::nullopt);
      continue;
    }
    const int64_t mid2 = *bid + *ask;
    if (haveMid) {
      const int64_t d = mid2 - lastMid2;
      if (nDiffs == diffs.size()) sum -= diffs[head], sumSq -= diffs[head] * diffs[head];
      else ++nDiffs;
      diffs[head] = d, sum += d, sumSq += d * d;
      head = (head + 1) % diffs.size();
    } else {
      firstMid = t;
    }
    haveMid = true;
    lastMid2 = mid2;
    r.exMmMid2[t] = mid2;

    const double s = mid2 / 2.0;
    double lo, hi;
    if (p.strategy == Strategy::AvellanedaStoikov) {
      const double var2 = nDiffs > 1 ? (double(sumSq) - double(sum) * sum / nDiffs) / (nDiffs - 1) : 0.0;
      const double var = var2 / 4.0;  // half-ticks^2 -> ticks^2
      const double qLots = double(l.q) / p.quoteSize;
      const double rsv = s - qLots * p.gamma * var * p.tau;
      const double delta = 0.5 * p.gamma * var * p.tau + std::log(1.0 + p.gamma / p.k) / p.gamma;
      lo = rsv - delta, hi = rsv + delta;
    } else {
      lo = s - double(p.fixedHalfSpread), hi = s + double(p.fixedHalfSpread);
    }
    // Round away from the mid, then post-only: stay one tick behind the other side's best.
    Price wantBid = std::min<Price>(static_cast<Price>(std::floor(lo)), *ask - 1);
    Price wantAsk = std::max<Price>(static_cast<Price>(std::ceil(hi)), *bid + 1);
    if (wantAsk <= wantBid) wantAsk = wantBid + 1;  // zero half-spread: never quote against itself
    const bool bidOk = l.q + int64_t(p.quoteSize) <= p.qmax && wantBid >= 0;
    const bool askOk = l.q - int64_t(p.quoteSize) >= -p.qmax && wantAsk < bandMax;
    // Move first the side that gets out of the way, so a new quote never meets the MM's
    // own stale quote on the other side (both orders can't be needed: bid < ask before and after).
    const detail::MmQuote& oldAsk = l.quote[1];
    auto quoteBid = [&] { bidOk ? place(Side::Buy, wantBid) : place(Side::Buy, std::nullopt); };
    auto quoteAsk = [&] { askOk ? place(Side::Sell, wantAsk) : place(Side::Sell, std::nullopt); };
    if (bidOk && oldAsk.qty && wantBid >= oldAsk.px) quoteAsk(), quoteBid();
    else quoteBid(), quoteAsk();
  }
  // Before the first two-sided book the ex-MM mid is undefined: backfill with the first value.
  for (std::size_t t = 0; t < std::min(firstMid, feed.size()); ++t)
    r.exMmMid2[t] = firstMid < feed.size() ? r.exMmMid2[firstMid] : 0;

  r.mmAggressorTrades = l.aggressorTrades;
  decompose(r, r.fv, l.cash, p.markoutH);
  return r;
}

}  // namespace lob
