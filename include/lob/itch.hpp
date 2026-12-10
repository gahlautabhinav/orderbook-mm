#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "lob/types.hpp"

namespace lob {

// NASDAQ TotalView-ITCH 5.0 message layouts (big-endian, 6-byte ns timestamp),
// each framed by a 2-byte big-endian length prefix as in ITCH replay files.
//
// Here the layouts carry an ORDER-ENTRY stream into our matching engine. Real
// ITCH is a post-match market-data feed; replaying it is book-building (v1.1).
// 'm' (market) and 'i' (IOC) are our own extension types, using the Add layout,
// because ITCH has no message for orders that never rest.
enum class MsgType : char {
  Add = 'A', Delete = 'D', Reduce = 'X', Replace = 'U', Execute = 'E',
  Market = 'm', Ioc = 'i', Unknown = '?'
};

struct Msg {
  MsgType type = MsgType::Unknown;
  Side side = Side::Buy;
  uint64_t ts = 0;      // ns since midnight (48 bits on the wire)
  OrderId id = 0;       // order reference number (original ref for U)
  OrderId newId = 0;    // U only
  Price price = 0;      // ticks; wire = ticks x 100 (4 implied decimals)
  Qty qty = 0;
  bool operator==(const Msg&) const = default;
};

inline constexpr std::size_t kMaxFrame = 2 + 36;

namespace detail {
inline void put(uint8_t*& p, uint64_t v, int bytes) {
  for (int i = bytes - 1; i >= 0; --i) *p++ = static_cast<uint8_t>(v >> (8 * i));
}
inline uint64_t get(const uint8_t* p, int bytes) {
  uint64_t v = 0;
  for (int i = 0; i < bytes; ++i) v = (v << 8) | p[i];
  return v;
}
inline std::size_t bodySize(MsgType t) {
  switch (t) {
    case MsgType::Add: case MsgType::Market: case MsgType::Ioc: return 36;
    case MsgType::Delete: return 19;
    case MsgType::Reduce: return 23;
    case MsgType::Replace: return 35;
    case MsgType::Execute: return 31;
    default: return 0;
  }
}
inline constexpr uint16_t kStockLocate = 1;
inline constexpr char kStock[9] = "ORDBK   ";
}  // namespace detail

// Writes one length-prefixed frame (at most kMaxFrame bytes). Returns bytes written.
inline std::size_t encode(const Msg& m, uint8_t* out) {
  using detail::put;
  const std::size_t body = detail::bodySize(m.type);
  assert(body > 0 && "cannot encode MsgType::Unknown");
  // The 4-byte ITCH price field holds price x 100 unsigned.
  assert(m.type == MsgType::Delete || m.type == MsgType::Reduce || m.type == MsgType::Execute ||
         (m.price >= 0 && static_cast<uint64_t>(m.price) * 100 <= UINT32_MAX));
  uint8_t* p = out;
  put(p, body, 2);
  *p++ = static_cast<uint8_t>(m.type);
  put(p, detail::kStockLocate, 2);
  put(p, 0, 2);  // tracking number
  put(p, m.ts, 6);
  switch (m.type) {
    case MsgType::Add: case MsgType::Market: case MsgType::Ioc:
      put(p, m.id, 8);
      *p++ = m.side == Side::Buy ? 'B' : 'S';
      put(p, m.qty, 4);
      std::memcpy(p, detail::kStock, 8);
      p += 8;
      put(p, static_cast<uint64_t>(m.price * 100), 4);
      break;
    case MsgType::Delete: put(p, m.id, 8); break;
    case MsgType::Reduce: put(p, m.id, 8); put(p, m.qty, 4); break;
    case MsgType::Replace:
      put(p, m.id, 8); put(p, m.newId, 8); put(p, m.qty, 4);
      put(p, static_cast<uint64_t>(m.price * 100), 4);
      break;
    case MsgType::Execute: put(p, m.id, 8); put(p, m.qty, 4); put(p, 0, 8); break;  // match number unused
    default: break;
  }
  return static_cast<std::size_t>(p - out);
}

// Decodes one frame from [in, in + avail). Returns bytes consumed, or 0 if the
// frame is incomplete (never reads past avail). Unknown types and bodies too
// short for their type are consumed and reported as MsgType::Unknown.
inline std::size_t decode(const uint8_t* in, std::size_t avail, Msg& out) {
  using detail::get;
  if (avail < 2) return 0;
  const std::size_t len = get(in, 2);
  if (avail < 2 + len) return 0;
  out = Msg{};
  if (len == 0) return 2;
  const uint8_t* b = in + 2;
  const auto t = static_cast<MsgType>(b[0]);
  const std::size_t need = detail::bodySize(t);
  if (need == 0 || len < need) return 2 + len;  // Unknown
  out.type = t;
  out.ts = get(b + 5, 6);
  out.id = get(b + 11, 8);
  switch (t) {
    case MsgType::Add: case MsgType::Market: case MsgType::Ioc:
      out.side = b[19] == 'S' ? Side::Sell : Side::Buy;
      out.qty = static_cast<Qty>(get(b + 20, 4));
      out.price = static_cast<Price>(get(b + 32, 4) / 100);
      break;
    case MsgType::Reduce: out.qty = static_cast<Qty>(get(b + 19, 4)); break;
    case MsgType::Replace:
      out.newId = get(b + 19, 8);
      out.qty = static_cast<Qty>(get(b + 27, 4));
      out.price = static_cast<Price>(get(b + 31, 4) / 100);
      break;
    case MsgType::Execute: out.qty = static_cast<Qty>(get(b + 19, 4)); break;
    default: break;
  }
  return 2 + len;
}

// Decodes every complete frame. *consumed = bytes used (stops at a truncated tail).
inline std::vector<Msg> decodeAll(std::span<const uint8_t> buf, std::size_t* consumed = nullptr) {
  std::vector<Msg> out;
  std::size_t off = 0;
  Msg m;
  while (std::size_t n = decode(buf.data() + off, buf.size() - off, m)) {
    out.push_back(m);
    off += n;
  }
  if (consumed) *consumed = off;
  return out;
}

// Applies one order-entry message to a book. Execute ('E', book-building only)
// and Unknown are ignored by the matching engine.
template <class Book>
void apply(Book& book, const Msg& m) {
  switch (m.type) {
    case MsgType::Add: book.add(m.id, m.side, m.price, m.qty); break;
    case MsgType::Delete: book.cancel(m.id); break;
    case MsgType::Reduce: book.reduce(m.id, m.qty); break;
    case MsgType::Replace: book.replace(m.id, m.newId, m.price, m.qty); break;
    case MsgType::Market: book.market(m.id, m.side, m.qty); break;
    case MsgType::Ioc: book.ioc(m.id, m.side, m.price, m.qty); break;
    default: break;
  }
}

}  // namespace lob
