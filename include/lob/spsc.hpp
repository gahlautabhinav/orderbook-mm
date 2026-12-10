#pragma once

#include <atomic>
#include <cstddef>
#include <mutex>
#include <queue>
#include <vector>

namespace lob {

// Bounded lock-free single-producer / single-consumer ring.
//
// - Capacity is a power of two, so the slot index is a mask, not a modulo.
// - Indices grow without wrapping (size_t); used slots = tail - head.
// - Producer-owned and consumer-owned fields sit on separate 64-byte cache lines,
//   so the two threads do not false-share.
// - Each side keeps a private cached copy of the other side's index and only
//   re-reads the shared atomic when the cache says full/empty. In steady state
//   most operations touch no cache line owned by the other core.
// - Release on publish, acquire on observe: a popped slot is fully written.
// Callers busy-spin on false (no blocking).
template <class T, std::size_t Cap>
class SpscQueue {
  static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "capacity must be a power of two");

 public:
  SpscQueue() : buf_(Cap) {}

  bool try_push(const T& v) {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t - headCache_ == Cap) {
      headCache_ = head_.load(std::memory_order_acquire);
      if (t - headCache_ == Cap) return false;
    }
    buf_[t & (Cap - 1)] = v;
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

  bool try_pop(T& v) {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h == tailCache_) {
      tailCache_ = tail_.load(std::memory_order_acquire);
      if (h == tailCache_) return false;
    }
    v = buf_[h & (Cap - 1)];
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

 private:
  alignas(64) std::atomic<std::size_t> tail_{0};  // producer line
  std::size_t headCache_ = 0;
  alignas(64) std::atomic<std::size_t> head_{0};  // consumer line
  std::size_t tailCache_ = 0;
  alignas(64) std::vector<T> buf_;
};

// Baseline with the same interface: std::mutex + std::queue, bounded.
template <class T>
class MutexQueue {
 public:
  explicit MutexQueue(std::size_t cap) : cap_(cap) {}

  bool try_push(const T& v) {
    std::lock_guard<std::mutex> g(m_);
    if (q_.size() == cap_) return false;
    q_.push(v);
    return true;
  }

  bool try_pop(T& v) {
    std::lock_guard<std::mutex> g(m_);
    if (q_.empty()) return false;
    v = q_.front();
    q_.pop();
    return true;
  }

 private:
  std::mutex m_;
  std::queue<T> q_;
  std::size_t cap_;
};

}  // namespace lob
