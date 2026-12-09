#pragma once

#include <functional>
#include <map>
#include <optional>

#include "lob/types.hpp"

namespace lob {

// Price levels in two std::maps (bids descending, asks ascending).
// Only non-empty levels are stored. No price band: every price is accepted.
class MapLevels {
 public:
  MapLevels(Price /*minPrice*/, Price /*maxPrice*/) {}

  bool inBand(Price) const { return true; }

  Level* find(Side s, Price p) { return s == Side::Buy ? findIn(bids_, p) : findIn(asks_, p); }
  const Level* find(Side s, Price p) const { return s == Side::Buy ? findIn(bids_, p) : findIn(asks_, p); }

  Level& getOrCreate(Side s, Price p) { return s == Side::Buy ? bids_[p] : asks_[p]; }

  void erase(Side s, Price p) {
    if (s == Side::Buy) bids_.erase(p);
    else asks_.erase(p);
  }

  std::optional<Price> best(Side s) const { return s == Side::Buy ? firstOf(bids_) : firstOf(asks_); }

  // Next worse non-empty price after p (lower for bids, higher for asks).
  std::optional<Price> next(Side s, Price p) const {
    return s == Side::Buy ? after(bids_, p) : after(asks_, p);
  }

 private:
  template <class M>
  static auto findIn(M& m, Price p) -> decltype(&m.begin()->second) {
    auto it = m.find(p);
    return it == m.end() ? nullptr : &it->second;
  }
  template <class M>
  static std::optional<Price> firstOf(const M& m) {
    if (m.empty()) return std::nullopt;
    return m.begin()->first;
  }
  template <class M>
  static std::optional<Price> after(const M& m, Price p) {
    auto it = m.upper_bound(p);  // map order already matches "worse" direction
    if (it == m.end()) return std::nullopt;
    return it->first;
  }

  std::map<Price, Level, std::greater<>> bids_;
  std::map<Price, Level> asks_;
};

}  // namespace lob
