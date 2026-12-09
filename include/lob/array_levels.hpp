#pragma once

#include <algorithm>
#include <cassert>
#include <optional>
#include <vector>

#include "lob/types.hpp"

namespace lob {

// Price levels in flat vectors indexed by (price - minPrice), one per side,
// covering the fixed band [minPrice, maxPrice). Prices outside the band are
// rejected by the book (inBand() == false), never clamped.
// A level is non-empty when count > 0. A best-price cursor per side avoids
// searching on every lookup.
class ArrayLevels {
 public:
  ArrayLevels(Price minPrice, Price maxPrice)
      : min_(minPrice),
        max_(maxPrice),
        bids_(static_cast<size_t>(maxPrice - minPrice)),
        asks_(static_cast<size_t>(maxPrice - minPrice)),
        bestBid_(minPrice - 1),
        bestAsk_(maxPrice) {
    assert(maxPrice > minPrice && "price band must be non-empty");
  }

  bool inBand(Price p) const { return p >= min_ && p < max_; }

  Level* find(Side s, Price p) {
    if (!inBand(p)) return nullptr;
    Level& l = at(s, p);
    return l.count ? &l : nullptr;
  }
  const Level* find(Side s, Price p) const {
    if (!inBand(p)) return nullptr;
    const Level& l = at(s, p);
    return l.count ? &l : nullptr;
  }

  // Caller has checked inBand(p).
  Level& getOrCreate(Side s, Price p) {
    if (s == Side::Buy) {
      if (p > bestBid_) bestBid_ = p;
    } else {
      if (p < bestAsk_) bestAsk_ = p;
    }
    return at(s, p);
  }

  // Called once the level at p has become empty.
  void erase(Side s, Price p) {
    at(s, p) = Level{};
    if (s == Side::Buy && p == bestBid_) bestBid_ = scanDown(p - 1);
    if (s == Side::Sell && p == bestAsk_) bestAsk_ = scanUp(p + 1);
  }

  Level* bestLevel(Side s) {
    if (s == Side::Buy) return bestBid_ >= min_ ? &at(Side::Buy, bestBid_) : nullptr;
    return bestAsk_ < max_ ? &at(Side::Sell, bestAsk_) : nullptr;
  }

  std::optional<Price> best(Side s) const {
    if (s == Side::Buy) return bestBid_ >= min_ ? std::optional<Price>(bestBid_) : std::nullopt;
    return bestAsk_ < max_ ? std::optional<Price>(bestAsk_) : std::nullopt;
  }

  std::optional<Price> next(Side s, Price p) const {
    if (s == Side::Buy) {
      Price q = scanDown(std::min(p - 1, max_ - 1));
      return q >= min_ ? std::optional<Price>(q) : std::nullopt;
    }
    Price q = scanUp(std::max(p + 1, min_));
    return q < max_ ? std::optional<Price>(q) : std::nullopt;
  }

 private:
  Level& at(Side s, Price p) { return (s == Side::Buy ? bids_ : asks_)[static_cast<size_t>(p - min_)]; }
  const Level& at(Side s, Price p) const {
    return (s == Side::Buy ? bids_ : asks_)[static_cast<size_t>(p - min_)];
  }

  // ponytail: linear scan over empty ticks when the best level empties. Cheap when
  // prices cluster at the touch (narrow profile); the wide profile measures the cost.
  // Upgrade path if it shows in the flamegraph: a bitmap of non-empty levels.
  Price scanDown(Price from) const {
    for (Price q = from; q >= min_; --q)
      if (at(Side::Buy, q).count) return q;
    return min_ - 1;
  }
  Price scanUp(Price from) const {
    for (Price q = from; q < max_; ++q)
      if (at(Side::Sell, q).count) return q;
    return max_;
  }

  Price min_, max_;
  std::vector<Level> bids_, asks_;
  Price bestBid_;  // min_ - 1 when empty
  Price bestAsk_;  // max_ when empty
};

}  // namespace lob
