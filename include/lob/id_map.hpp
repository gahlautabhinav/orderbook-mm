#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "lob/types.hpp"

namespace lob {

// Order id -> pool index. Flat open-addressing table with linear probing,
// replacing a node-based std::unordered_map (one heap node per order, hashed
// twice per add). Capacity is fixed at construction: the next power of two at
// least twice the maximum number of live entries, so the load factor stays at
// or below 0.5 and the table never rehashes. Erase uses backward-shift
// deletion, so there are no tombstones and probe chains never degrade.
class IdMap {
 public:
  explicit IdMap(std::size_t maxEntries) {
    std::size_t cap = 16;
    while (cap < 2 * maxEntries) cap <<= 1;
    slots_.resize(cap);
    mask_ = cap - 1;
    maxEntries_ = maxEntries;
  }

  uint32_t* find(OrderId k) {
    for (std::size_t i = home(k);; i = (i + 1) & mask_) {
      Slot& s = slots_[i];
      if (s.val == NIL) return nullptr;
      if (s.key == k) return &s.val;
    }
  }
  bool contains(OrderId k) { return find(k) != nullptr; }

  // False if k is already present (value unchanged).
  bool insert(OrderId k, uint32_t v) {
    assert(v != NIL && size_ < maxEntries_);
    std::size_t i = home(k);
    for (; slots_[i].val != NIL; i = (i + 1) & mask_)
      if (slots_[i].key == k) return false;
    slots_[i] = {k, v};
    ++size_;
    return true;
  }

  bool erase(OrderId k) {
    std::size_t i = home(k);
    for (;; i = (i + 1) & mask_) {
      if (slots_[i].val == NIL) return false;
      if (slots_[i].key == k) break;
    }
    // Backward shift: pull later entries of the chain into the hole when their
    // home slot is not cyclically within (hole, j].
    for (std::size_t j = i;;) {
      j = (j + 1) & mask_;
      if (slots_[j].val == NIL) break;
      std::size_t h = home(slots_[j].key);
      bool movable = j > i ? (h <= i || h > j) : (h <= i && h > j);
      if (movable) {
        slots_[i] = slots_[j];
        i = j;
      }
    }
    slots_[i].val = NIL;
    --size_;
    return true;
  }

  std::size_t size() const { return size_; }

 private:
  struct Slot {
    OrderId key = 0;
    uint32_t val = NIL;  // NIL marks an empty slot, so key 0 is a valid id
  };
  // Low-bit hashing (id & mask), like libstdc++'s identity hash for integers.
  // Order ids are near-sequential, so recently used ids sit in neighbouring
  // slots and stay in cache. A first attempt used Fibonacci hashing, which
  // scattered them over the whole table and missed cache on almost every lookup
  // (logged as optimization 1a, a regression).
  // ponytail: ids sharing their low bits (e.g. large power-of-two strides) would
  // collide into long probe chains; mix the bits first if a feed ever does that.
  std::size_t home(OrderId k) const { return static_cast<std::size_t>(k) & mask_; }

  std::vector<Slot> slots_;
  std::size_t mask_ = 0, size_ = 0, maxEntries_ = 0;
};

}  // namespace lob
