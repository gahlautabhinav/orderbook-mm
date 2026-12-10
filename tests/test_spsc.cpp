#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <thread>

#include "lob/spsc.hpp"

using namespace lob;

TEST(Spsc, FullAndEmpty) {
  SpscQueue<int, 4> q;
  for (int i = 0; i < 4; ++i) EXPECT_TRUE(q.try_push(i));
  EXPECT_FALSE(q.try_push(4));
  int v = -1;
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(q.try_pop(v));
    EXPECT_EQ(v, i);
  }
  EXPECT_FALSE(q.try_pop(v));
  EXPECT_TRUE(q.try_push(5));  // wraps around
  ASSERT_TRUE(q.try_pop(v));
  EXPECT_EQ(v, 5);
}

template <class Q>
void twoThreads(Q& q, uint64_t n) {
  std::thread producer([&] {
    for (uint64_t i = 1; i <= n; ++i)
      while (!q.try_push(i)) {
      }
    q.flush();
  });
  uint64_t last = 0, count = 0, v = 0;
  bool ordered = true;
  while (count < n) {
    if (!q.try_pop(v)) continue;
    ordered &= v == last + 1;
    last = v;
    ++count;
  }
  producer.join();
  EXPECT_TRUE(ordered);
  EXPECT_EQ(count, n);
  EXPECT_FALSE(q.try_pop(v));
}

// Batched queue (Cap >= 256): pushes stay invisible until a batch fills or flush().
TEST(Spsc, BatchedVisibilityAndFlush) {
  auto q = std::make_unique<SpscQueue<int, 256>>();
  static_assert(SpscQueue<int, 256>::kBatch == 64);
  int v = 0;
  for (int i = 0; i < 10; ++i) ASSERT_TRUE(q->try_push(i));
  EXPECT_FALSE(q->try_pop(v));  // not published yet
  q->flush();
  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(q->try_pop(v));
    EXPECT_EQ(v, i);
  }
  // The 10 freed slots are invisible to the producer until the consumer
  // publishes; it does so when it finds the queue empty.
  EXPECT_FALSE(q->try_pop(v));
  for (int i = 0; i < 256; ++i) ASSERT_TRUE(q->try_push(i));  // fills; batches publish on the way
  EXPECT_FALSE(q->try_push(256));                              // full -> flushes, then reports full
  for (int i = 0; i < 256; ++i) {
    ASSERT_TRUE(q->try_pop(v));
    EXPECT_EQ(v, i);
  }
  EXPECT_FALSE(q->try_pop(v));
}

TEST(Spsc, TwoThreadsOrderPreserved) {
  auto q = std::make_unique<SpscQueue<uint64_t, 1024>>();
  twoThreads(*q, 10'000'000);
}

TEST(MutexQueue, TwoThreadsOrderPreserved) {
  MutexQueue<uint64_t> q(1024);
  twoThreads(q, 1'000'000);
}
