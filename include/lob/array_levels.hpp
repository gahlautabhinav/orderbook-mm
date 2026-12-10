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
// searching on every lookup, and a bitmap of non-empty levels per side finds
// the next best price 64 ticks per step when the best level empties.
class ArrayLevels {
 public:
  ArrayLevels(Price minPrice, Price maxPrice)
      : min_(minPrice),
        max_(maxPrice),
        bids_(static_cast<size_t>(maxPrice - minPrice)),
        asks_(static_cast<size_t>(maxPrice - minPrice)),
        bidBits_(static_cast<size_t>(maxPrice - minPrice + 63) / 64),
        askBits_(static_cast<size_t>(maxPrice - minPrice + 63) / 64),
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
    const auto i = static_cast<size_t>(p - min_);
    bits(s)[i >> 6] |= 1ull << (i & 63);
    return at(s, p);
  }

  // Called once the level at p has become empty.
  void erase(Side s, Price p) {
    at(s, p) = Level{};
    const auto i = static_cast<size_t>(p - min_);
    bits(s)[i >> 6] &= ~(1ull << (i & 63));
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

  std::vector<uint64_t>& bits(Side s) { return s == Side::Buy ? bidBits_ : askBits_; }

  // Highest non-empty bid at or below `from` (min_ - 1 if none).
  // ponytail: still a linear walk, but over 64-tick words (313 words for a
  // 20 000-tick band). A second summary level would make it O(1) if ever needed.
  Price scanDown(Price from) const {
    if (from < min_) return min_ - 1;
    const auto i = static_cast<size_t>(from - min_);
    size_t w = i >> 6;
    uint64_t word = bidBits_[w] & (~0ull >> (63 - (i & 63)));
    while (!word) {
      if (w == 0) return min_ - 1;
      word = bidBits_[--w];
    }
    return min_ + static_cast<Price>((w << 6) + 63 - static_cast<size_t>(__builtin_clzll(word)));
  }
  // Lowest non-empty ask at or above `from` (max_ if none).
  Price scanUp(Price from) const {
    if (from >= max_) return max_;
    const auto i = static_cast<size_t>(from - min_);
    size_t w = i >> 6;
    uint64_t word = askBits_[w] & (~0ull << (i & 63));
    while (!word) {
      if (++w == askBits_.size()) return max_;
      word = askBits_[w];
    }
    return min_ + static_cast<Price>((w << 6) + static_cast<size_t>(__builtin_ctzll(word)));
  }

  Price min_, max_;
  std::vector<Level> bids_, asks_;
  std::vector<uint64_t> bidBits_, askBits_;  // bit i set <=> level min_ + i non-empty
  Price bestBid_;  // min_ - 1 when empty
  Price bestAsk_;  // max_ when empty
};

}  // namespace lob
