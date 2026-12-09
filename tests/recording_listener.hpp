#pragma once

#include <vector>

#include "lob/types.hpp"

// Records every book callback, for exact event-sequence assertions.
struct Event {
  char kind;     // 'T' trade, 'A' accept, 'C' cancel, 'R' reject
  lob::OrderId a = 0;  // aggressor / order id
  lob::OrderId b = 0;  // resting id (T) or RejectReason (R)
  lob::Side side = lob::Side::Buy;
  lob::Price px = 0;
  lob::Qty qty = 0;
  bool operator==(const Event&) const = default;
};

struct RecordingListener {
  std::vector<Event> events;

  void onTrade(lob::OrderId agg, lob::OrderId rest, lob::Side s, lob::Price px, lob::Qty q) {
    events.push_back({'T', agg, rest, s, px, q});
  }
  void onAccept(lob::OrderId id) { events.push_back({'A', id}); }
  void onCancel(lob::OrderId id, lob::Qty q) { events.push_back({'C', id, 0, lob::Side::Buy, 0, q}); }
  void onReject(lob::OrderId id, lob::RejectReason r) {
    events.push_back({'R', id, static_cast<lob::OrderId>(r)});
  }

  std::vector<Event> trades() const {
    std::vector<Event> t;
    for (const auto& e : events)
      if (e.kind == 'T') t.push_back(e);
    return t;
  }
};
