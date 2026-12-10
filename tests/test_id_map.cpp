#include <gtest/gtest.h>

#include <random>
#include <unordered_map>

#include "lob/id_map.hpp"

using namespace lob;

TEST(IdMap, BasicInsertFindErase) {
  IdMap m(8);
  EXPECT_TRUE(m.insert(5, 50));
  EXPECT_FALSE(m.insert(5, 51));  // duplicate keeps the first value
  ASSERT_NE(m.find(5), nullptr);
  EXPECT_EQ(*m.find(5), 50u);
  EXPECT_EQ(m.find(6), nullptr);
  EXPECT_TRUE(m.contains(5));
  EXPECT_TRUE(m.erase(5));
  EXPECT_FALSE(m.erase(5));
  EXPECT_EQ(m.size(), 0u);
  EXPECT_TRUE(m.insert(0, 1));  // id 0 is a valid key
  EXPECT_EQ(*m.find(0), 1u);
}

// Random ops against std::unordered_map, small table so probe chains wrap and
// backward-shift deletion is exercised constantly.
TEST(IdMap, MatchesUnorderedMapUnderChurn) {
  IdMap m(64);
  std::unordered_map<OrderId, uint32_t> ref;
  std::mt19937_64 rng(3);
  std::uniform_int_distribution<OrderId> key(0, 200);
  for (uint32_t i = 0; i < 200'000; ++i) {
    OrderId k = key(rng);
    if (rng() % 2 && ref.size() < 64) {
      EXPECT_EQ(m.insert(k, i), ref.emplace(k, i).second);
    } else {
      EXPECT_EQ(m.erase(k), ref.erase(k) == 1);
    }
    ASSERT_EQ(m.size(), ref.size());
    if (i % 1000 != 0) continue;
    for (OrderId q = 0; q <= 200; ++q) {
      auto it = ref.find(q);
      const uint32_t* v = m.find(q);
      ASSERT_EQ(v != nullptr, it != ref.end()) << "key " << q << " op " << i;
      if (v) {
        ASSERT_EQ(*v, it->second);
      }
    }
  }
}
