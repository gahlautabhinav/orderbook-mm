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

  // Matching empties the best level most of the time: erase it by iterator, no search.
  void erase(Side s, Price p) {
    if (s == Side::Buy) eraseIn(bids_, p);
    else eraseIn(asks_, p);
  }

  std::optional<Price> best(Side s) const { return s == Side::Buy ? firstOf(bids_) : firstOf(asks_); }

  Level* bestLevel(Side s) { return s == Side::Buy ? firstLevel(bids_) : firstLevel(asks_); }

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
  static void eraseIn(M& m, Price p) {
    if (!m.empty() && m.begin()->first == p) m.erase(m.begin());
    else m.erase(p);
  }
  template <class M>
  static Level* firstLevel(M& m) {
    return m.empty() ? nullptr : &m.begin()->second;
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
