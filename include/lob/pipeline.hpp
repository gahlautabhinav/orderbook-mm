#pragma once

#include <pthread.h>
#include <sched.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <span>
#include <thread>

#include "lob/itch.hpp"

namespace lob {

struct PipelineResult {
  uint64_t msgs = 0;   // messages applied by the book thread (sentinel excluded)
  double seconds = 0;  // wall time from thread start to both threads joined
};

// Pins the calling thread to one CPU; cpu < 0 leaves it unpinned.
// (WSL2 honours affinity loosely: the vCPU itself can still migrate on the host.)
inline void pinThisThread(int cpu) {
  if (cpu < 0) return;
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  // A benchmark that claims pinning must not run unpinned (e.g. a CI runner with
  // fewer CPUs than requested), so failing to pin is fatal.
  if (pthread_setaffinity_np(pthread_self(), sizeof(set), &set) != 0) {
    std::fprintf(stderr, "cannot pin thread to CPU %d\n", cpu);
    std::abort();
  }
}

// Feed thread decodes frames and pushes Msg into the queue; book thread pops
// and applies each one (book == nullptr: pop and count only, i.e. queue
// throughput including decode). End of stream is a sentinel message.
// Both sides busy-spin on a full/empty queue.
template <class Queue, class Book>
PipelineResult runPipeline(std::span<const uint8_t> feed, Queue& q, Book* book, int feedCpu, int bookCpu) {
  const Msg sentinel{MsgType::Unknown, Side::Buy, 0, ~0ull, ~0ull, 0, 0};
  uint64_t applied = 0;

  auto t0 = std::chrono::steady_clock::now();
  std::thread producer([&] {
    pinThisThread(feedCpu);
    std::size_t off = 0;
    Msg m;
    while (std::size_t n = decode(feed.data() + off, feed.size() - off, m)) {
      off += n;
      while (!q.try_push(m)) {
      }
    }
    while (!q.try_push(sentinel)) {
    }
    q.flush();
  });
  std::thread consumer([&] {
    pinThisThread(bookCpu);
    Msg m;
    for (;;) {
      if (!q.try_pop(m)) continue;
      if (m == sentinel) break;
      if (book) apply(*book, m);
      ++applied;
    }
  });
  producer.join();
  consumer.join();
  auto t1 = std::chrono::steady_clock::now();
  return {applied, std::chrono::duration<double>(t1 - t0).count()};
}

}  // namespace lob
