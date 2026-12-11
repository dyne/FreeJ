#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

// One PipeWire producer, one analysis consumer. Storage lasts for the capture
// lifetime once enabled. The consumer releases a block after processing it.
class BeatCaptureQueue {
public:
  static constexpr unsigned blockFrames = 512, capacity = 64;
  struct Block {
    std::array<float, blockFrames> pcm;
    uint64_t first;
    unsigned count, rate, ticket, generation;
  };

  void write(const float *pcm, unsigned frames, uint64_t first, unsigned rate, unsigned ticket) {
    auto generation = generation_.load(std::memory_order_relaxed);
    if (!(generation & 1)) generation_.store(++generation, std::memory_order_release);
    const auto write = write_.load(std::memory_order_relaxed);
    const auto free = capacity - (write - read_.load(std::memory_order_acquire));
    if (uint64_t(frames) > uint64_t(free) * blockFrames) {
      droppedFrames_.fetch_add(frames, std::memory_order_relaxed);
      if (!overrun_) generation_.fetch_add(2, std::memory_order_release);
      overrun_ = true;
      return;
    }
    overrun_ = false;
    unsigned next = write;
    for (unsigned offset = 0; offset < frames;) {
      auto &b = blocks_[next++ % capacity];
      b.first = first + offset;
      b.count = std::min(frames - offset, blockFrames);
      b.rate = rate;
      b.ticket = ticket;
      b.generation = generation;
      std::copy_n(pcm + offset, b.count, b.pcm.begin());
      offset += b.count;
    }
    write_.store(next, std::memory_order_release);
  }

  void gap(uint64_t missingFrames = 0) {
    if (missingFrames) droppedFrames_.fetch_add(missingFrames, std::memory_order_relaxed);
    if (generation_.load(std::memory_order_relaxed) & 1)
      generation_.fetch_add(1, std::memory_order_release);
    overrun_ = false;
  }
  unsigned generation() const { return generation_.load(std::memory_order_acquire); }
  uint64_t droppedFrames() const { return droppedFrames_.load(std::memory_order_relaxed); }

  const Block *front() const {
    const auto read = read_.load(std::memory_order_relaxed);
    if (read == write_.load(std::memory_order_acquire)) return nullptr;
    return &blocks_[read % capacity];
  }
  void pop() { read_.store(read_.load(std::memory_order_relaxed) + 1, std::memory_order_release); }

private:
  static_assert(std::atomic<uint64_t>::is_always_lock_free);
  std::array<Block, capacity> blocks_;
  std::atomic<unsigned> write_{0}, read_{0}, generation_{0};
  std::atomic<uint64_t> droppedFrames_{0};
  bool overrun_ = false;
};
