#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "lob/types.hpp"

namespace lob {

// Single-instrument limit order book with price-time priority.
//
// Levels: MapLevels or ArrayLevels. Both share everything below: the matching
// loop, the preallocated order pool and the intrusive FIFO per level, so a
// benchmark difference between the two comes from level lookup alone. The book
// asks a store for the best level once per level visited and hands the Level*
// back on removal, so neither store pays for repeated key searches.
// Listener: receives trade / accept / cancel / reject callbacks (NullListener = no cost).
// Listeners must not call back into the book from a callback (callbacks fire
// mid-update); act after the book call returns.
// Executions always happen at the resting order's price.
template <class Levels, class Listener = NullListener>
class OrderBook {
 public:
  struct Stats {
    uint64_t unknownIds = 0;  // cancel/reduce/replace of an id that is not live
    uint64_t rejects = 0;
  };

  OrderBook(Listener& listener, std::size_t poolCapacity, Price minPrice, Price maxPrice)
      : l_(listener), levels_(minPrice, maxPrice), pool_(poolCapacity) {
    assert(poolCapacity < NIL && "pool indices are uint32 with NIL = UINT32_MAX");
    for (std::size_t i = 0; i < poolCapacity; ++i)
      pool_[i].next = i + 1 < poolCapacity ? static_cast<uint32_t>(i + 1) : NIL;
    free_ = poolCapacity ? 0 : NIL;
    // ponytail: node-based std::unordered_map. Swap for open addressing only if
    // the flamegraph shows it; that would be a logged optimization step.
    ids_.reserve(poolCapacity);
  }

  // Limit order: match while crossing, rest the remainder.
  void add(OrderId id, Side s, Price px, Qty qty) {
    if (!validate(id, qty)) return;
    if (!levels_.inBand(px)) return reject(id, RejectReason::OutOfBand);
    if (free_ == NIL) return reject(id, RejectReason::PoolFull);
    qty = match(id, s, px, qty, true);
    if (qty) rest(id, s, px, qty);
  }

  // Market order: match until filled or the opposite side is empty; remainder cancelled.
  void market(OrderId id, Side s, Qty qty) {
    if (!validate(id, qty)) return;
    qty = match(id, s, 0, qty, false);
    if (qty) l_.onCancel(id, qty);
  }

  // Immediate-or-cancel: match while crossing px; remainder cancelled, never rests.
  void ioc(OrderId id, Side s, Price px, Qty qty) {
    if (!validate(id, qty)) return;
    qty = match(id, s, px, qty, true);
    if (qty) l_.onCancel(id, qty);
  }

  bool cancel(OrderId id) {
    auto it = ids_.find(id);
    if (it == ids_.end()) return ++stats_.unknownIds, false;
    uint32_t idx = it->second;
    const Order& o = pool_[idx];
    l_.onCancel(id, o.qty);
    remove(idx, levels_.find(o.side, o.price));
    return true;
  }

  // ITCH X (partial cancel): same id, keeps priority. by >= remaining qty = full cancel.
  bool reduce(OrderId id, Qty by) {
    if (by == 0) return false;
    auto it = ids_.find(id);
    if (it == ids_.end()) return ++stats_.unknownIds, false;
    Order& o = pool_[it->second];
    if (by >= o.qty) return cancel(id);
    o.qty -= by;
    levels_.find(o.side, o.price)->totalQty -= by;
    l_.onCancel(id, by);
    return true;
  }

  // ITCH U (replace): old id removed, new id added at the back of the queue.
  // All checks happen first, so a rejected replace leaves the old order untouched.
  bool replace(OrderId oldId, OrderId newId, Price px, Qty qty) {
    auto it = ids_.find(oldId);
    if (it == ids_.end()) return ++stats_.unknownIds, false;
    if (qty == 0) return reject(newId, RejectReason::ZeroQty), false;
    if (newId != oldId && ids_.count(newId)) return reject(newId, RejectReason::DuplicateId), false;
    if (!levels_.inBand(px)) return reject(newId, RejectReason::OutOfBand), false;
    Side s = pool_[it->second].side;
    cancel(oldId);
    add(newId, s, px, qty);
    return true;
  }

  std::optional<Price> bestBid() const { return levels_.best(Side::Buy); }
  std::optional<Price> bestAsk() const { return levels_.best(Side::Sell); }

  uint64_t levelQty(Side s, Price px) const {
    const Level* lv = levels_.find(s, px);
    return lv ? lv->totalQty : 0;
  }

  std::optional<Price> nextLevel(Side s, Price px) const { return levels_.next(s, px); }

  // Top n non-empty levels of one side, best first: (price, total qty).
  std::vector<std::pair<Price, uint64_t>> depth(Side s, std::size_t n) const {
    std::vector<std::pair<Price, uint64_t>> out;
    for (auto p = levels_.best(s); p && out.size() < n; p = levels_.next(s, *p))
      out.emplace_back(*p, levelQty(s, *p));
    return out;
  }

  std::size_t orderCount() const { return ids_.size(); }
  const Stats& stats() const { return stats_; }

 private:
  struct Order {
    OrderId id = 0;
    Price price = 0;
    Qty qty = 0;
    Side side = Side::Buy;
    uint32_t prev = NIL, next = NIL;  // pool indices: FIFO links, or free-list link when free
  };

  bool validate(OrderId id, Qty qty) {
    if (qty == 0) return reject(id, RejectReason::ZeroQty), false;
    if (ids_.count(id)) return reject(id, RejectReason::DuplicateId), false;
    return true;
  }

  void reject(OrderId id, RejectReason r) {
    ++stats_.rejects;
    l_.onReject(id, r);
  }

  static bool crosses(Side s, Price limit, Price oppBest) {
    return s == Side::Buy ? limit >= oppBest : limit <= oppBest;
  }

  // Fills the aggressor against the opposite side in price-time order.
  // Returns the unfilled quantity.
  Qty match(OrderId aggId, Side s, Price limit, Qty qty, bool hasLimit) {
    const Side opp = opposite(s);
    while (qty) {
      Level* lv = levels_.bestLevel(opp);
      if (!lv || (hasLimit && !crosses(s, limit, pool_[lv->head].price))) break;
      while (qty && lv->head != NIL) {
        uint32_t idx = lv->head;
        Order& o = pool_[idx];
        Qty fill = std::min(qty, o.qty);
        o.qty -= fill;
        lv->totalQty -= fill;
        qty -= fill;
        l_.onTrade(aggId, o.id, s, o.price, fill);
        if (o.qty == 0) {
          bool lastInLevel = lv->count == 1;
          remove(idx, lv);  // erases the level when it was the last order: lv is dead after this
          if (lastInLevel) break;
        }
      }
    }
    return qty;
  }

  void rest(OrderId id, Side s, Price px, Qty qty) {
    uint32_t idx = free_;
    free_ = pool_[idx].next;
    Order& o = pool_[idx];
    o = Order{id, px, qty, s, NIL, NIL};
    Level& lv = levels_.getOrCreate(s, px);
    o.prev = lv.tail;
    if (lv.tail != NIL) pool_[lv.tail].next = idx;
    else lv.head = idx;
    lv.tail = idx;
    ++lv.count;
    lv.totalQty += qty;
    ids_.emplace(id, idx);
    l_.onAccept(id);
  }

  // Unlinks an order from its level (erasing the level if it empties) and frees its slot.
  void remove(uint32_t idx, Level* lv) {
    Order& o = pool_[idx];
    if (o.prev != NIL) pool_[o.prev].next = o.next;
    else lv->head = o.next;
    if (o.next != NIL) pool_[o.next].prev = o.prev;
    else lv->tail = o.prev;
    lv->totalQty -= o.qty;
    if (--lv->count == 0) levels_.erase(o.side, o.price);
    ids_.erase(o.id);
    o.next = free_;
    free_ = idx;
  }

  Listener& l_;
  Levels levels_;
  std::vector<Order> pool_;
  uint32_t free_ = NIL;
  std::unordered_map<OrderId, uint32_t> ids_;
  Stats stats_;
};

}  // namespace lob
