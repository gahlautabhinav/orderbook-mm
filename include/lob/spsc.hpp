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
// - Batched publication: each side keeps its own index privately and stores it
//   to the shared atomic only every kBatch operations (or when it would
//   otherwise stall), so the other core's cache line is invalidated once per
//   batch instead of once per message. Cost: items become visible up to kBatch
//   pushes late, so the producer must call flush() when it stops pushing.
// Callers busy-spin on false (no blocking).
template <class T, std::size_t Cap>
class SpscQueue {
  static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "capacity must be a power of two");

 public:
  static constexpr std::size_t kBatch = Cap >= 256 ? 64 : 1;

  SpscQueue() : buf_(Cap) {}

  bool try_push(const T& v) {
    if (tailLocal_ - headCache_ == Cap) {
      headCache_ = head_.load(std::memory_order_acquire);
      if (tailLocal_ - headCache_ == Cap) {
        flush();  // full: make everything pushed so far visible before spinning
        return false;
      }
    }
    buf_[tailLocal_ & (Cap - 1)] = v;
    if (++tailLocal_ - tailPublished_ >= kBatch) flush();
    return true;
  }

  // Producer: publish every pushed item now.
  void flush() {
    tail_.store(tailLocal_, std::memory_order_release);
    tailPublished_ = tailLocal_;
  }

  bool try_pop(T& v) {
    if (headLocal_ == tailCache_) {
      publishHead();  // looks empty: hand freed slots back before re-reading tail
      tailCache_ = tail_.load(std::memory_order_acquire);
      if (headLocal_ == tailCache_) return false;
    }
    v = buf_[headLocal_ & (Cap - 1)];
    if (++headLocal_ - headPublished_ >= kBatch) publishHead();
    return true;
  }

 private:
  void publishHead() {
    head_.store(headLocal_, std::memory_order_release);
    headPublished_ = headLocal_;
  }

  // Producer line: shared tail plus producer-private state.
  alignas(64) std::atomic<std::size_t> tail_{0};
  std::size_t tailLocal_ = 0, tailPublished_ = 0, headCache_ = 0;
  // Consumer line: shared head plus consumer-private state.
  alignas(64) std::atomic<std::size_t> head_{0};
  std::size_t headLocal_ = 0, headPublished_ = 0, tailCache_ = 0;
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

  void flush() {}  // same interface as SpscQueue; nothing is deferred here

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
