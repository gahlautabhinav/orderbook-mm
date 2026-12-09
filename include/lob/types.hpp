#pragma once

#include <cstdint>

namespace lob {

using Price = int64_t;    // integer ticks; 1 tick = $0.01
using Qty = uint32_t;     // shares
using OrderId = uint64_t;

enum class Side : uint8_t { Buy, Sell };
enum class RejectReason : uint8_t { OutOfBand, PoolFull, DuplicateId, ZeroQty };

constexpr Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }

inline constexpr uint32_t NIL = UINT32_MAX;

// One price level: aggregate quantity plus an intrusive FIFO of pool indices.
struct Level {
  uint64_t totalQty = 0;
  uint32_t count = 0;
  uint32_t head = NIL;
  uint32_t tail = NIL;
};

// Default listener: every callback is an empty inline function, so it compiles away.
struct NullListener {
  void onTrade(OrderId /*aggressor*/, OrderId /*resting*/, Side /*aggressorSide*/, Price, Qty) {}
  void onAccept(OrderId) {}             // order rests in the book
  void onCancel(OrderId, Qty) {}        // explicit cancel/reduce, or market/IOC remainder
  void onReject(OrderId, RejectReason) {}
};

}  // namespace lob
