#include <gtest/gtest.h>

#include "lob/array_levels.hpp"
#include "lob/itch.hpp"
#include "lob/order_book.hpp"
#include "recording_listener.hpp"

using namespace lob;

namespace {

std::vector<Msg> sampleMsgs() {
  return {
      {MsgType::Add, Side::Buy, 1000, 1, 0, 10000, 300},
      {MsgType::Add, Side::Sell, 1100, 2, 0, 10002, 100},
      {MsgType::Reduce, Side::Buy, 1200, 1, 0, 0, 100},
      {MsgType::Replace, Side::Buy, 1300, 2, 7, 10003, 200},
      {MsgType::Delete, Side::Buy, 1400, 7, 0, 0, 0},
      {MsgType::Execute, Side::Buy, 1500, 1, 0, 0, 50},
      {MsgType::Market, Side::Sell, 1600, 8, 0, 0, 400},
      {MsgType::Ioc, Side::Buy, 1700, 9, 0, 10004, 500},
  };
}

std::vector<uint8_t> encodeAll(const std::vector<Msg>& ms) {
  std::vector<uint8_t> buf(ms.size() * kMaxFrame);
  std::size_t n = 0;
  for (const auto& m : ms) n += encode(m, buf.data() + n);
  buf.resize(n);
  return buf;
}

}  // namespace

TEST(Itch, RoundTripAllTypes) {
  auto ms = sampleMsgs();
  auto buf = encodeAll(ms);
  std::size_t consumed = 0;
  auto out = decodeAll(buf, &consumed);
  EXPECT_EQ(consumed, buf.size());
  ASSERT_EQ(out.size(), ms.size());
  for (std::size_t i = 0; i < ms.size(); ++i) EXPECT_EQ(out[i], ms[i]) << "msg " << i;
}

TEST(Itch, FrameSizesMatchItch50) {
  auto ms = sampleMsgs();
  const std::size_t body[] = {36, 36, 23, 35, 19, 31, 36, 36};
  uint8_t buf[kMaxFrame];
  for (std::size_t i = 0; i < ms.size(); ++i) {
    std::size_t n = encode(ms[i], buf);
    EXPECT_EQ(n, 2 + body[i]) << "msg " << i;
    EXPECT_EQ((buf[0] << 8) | buf[1], static_cast<int>(body[i]));
  }
}

TEST(Itch, AddLayoutMatchesSpec) {
  uint8_t buf[kMaxFrame];
  encode({MsgType::Add, Side::Sell, 0x010203040506ull, 0x1122334455667788ull, 0, 10002, 300}, buf);
  const uint8_t* b = buf + 2;
  EXPECT_EQ(b[0], 'A');
  EXPECT_EQ((b[1] << 8) | b[2], 1);                       // stock locate
  EXPECT_EQ(b[5], 0x01); EXPECT_EQ(b[10], 0x06);          // 6-byte timestamp, big-endian
  EXPECT_EQ(b[11], 0x11); EXPECT_EQ(b[18], 0x88);         // order reference number
  EXPECT_EQ(b[19], 'S');
  EXPECT_EQ((b[22] << 8) | b[23], 300);                   // shares
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(b + 24), 8), "ORDBK   ");
  uint32_t px = (uint32_t(b[32]) << 24) | (b[33] << 16) | (b[34] << 8) | b[35];
  EXPECT_EQ(px, 10002u * 100);                            // ticks x 100 = 4 implied decimals
}

TEST(Itch, TruncatedFrameStops) {
  auto ms = sampleMsgs();
  ms.resize(3);
  auto buf = encodeAll(ms);
  std::size_t firstTwo = buf.size() - (2 + 23);  // third message is X (23-byte body)
  buf.resize(buf.size() - 5);
  std::size_t consumed = 0;
  auto out = decodeAll(buf, &consumed);
  EXPECT_EQ(out.size(), 2u);
  EXPECT_EQ(consumed, firstTwo);
}

TEST(Itch, LengthBeyondBufferNoOverread) {
  std::vector<uint8_t> buf(10, 0);
  buf[0] = 0xFF; buf[1] = 0xFF;  // claims a 65 535-byte body
  Msg m{};
  EXPECT_EQ(decode(buf.data(), buf.size(), m), 0u);
  EXPECT_EQ(decode(buf.data(), 1, m), 0u);
}

TEST(Itch, UnknownAndShortBodiesSkipped) {
  std::vector<uint8_t> buf = {0, 3, 'Z', 1, 2,   // unknown type
                              0, 5, 'A', 0, 0, 0, 0};  // 'A' with a body too short to be an Add
  Msg m{};
  EXPECT_EQ(decode(buf.data(), buf.size(), m), 5u);
  EXPECT_EQ(m.type, MsgType::Unknown);
  EXPECT_EQ(decode(buf.data() + 5, buf.size() - 5, m), 7u);
  EXPECT_EQ(m.type, MsgType::Unknown);
}

TEST(Itch, ApplyDrivesBook) {
  RecordingListener rec;
  OrderBook<ArrayLevels, RecordingListener> book{rec, 64, 0, 20000};
  for (const auto& m : sampleMsgs()) apply(book, m);
  // add 1 buy 300@10000; add 2 sell 100@10002; reduce 1 by 100; replace 2 -> 7 sell 200@10003;
  // delete 7; execute ignored; market sell 400 hits 1 (200 left) -> 200 cancelled; ioc buy finds no asks.
  EXPECT_EQ(rec.trades(), (std::vector<Event>{{'T', 8, 1, Side::Sell, 10000, 200}}));
  EXPECT_EQ(book.orderCount(), 0u);
}
