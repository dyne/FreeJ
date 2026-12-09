#pragma once

#include <atomic>
#include <cerrno>
#include <csignal>
#include <system_error>

namespace freej_engine {

// One foreground command owns SIGINT at a time. The handler only records it
// so normal threads can cancel work and run their usual cleanup.
class InterruptSignal {
public:
  InterruptSignal() {
    requested_.store(0, std::memory_order_relaxed);
    struct sigaction action{};
    action.sa_handler = record;
    sigemptyset(&action.sa_mask);
    if (::sigaction(SIGINT, &action, &previous_) < 0)
      throw std::system_error(errno, std::generic_category(), "install interrupt handler");
  }
  ~InterruptSignal() {
    ::sigaction(SIGINT, &previous_, nullptr);
    requested_.store(0, std::memory_order_relaxed);
  }
  InterruptSignal(const InterruptSignal &) = delete;
  InterruptSignal &operator=(const InterruptSignal &) = delete;

  static bool requested() { return requested_.load(std::memory_order_relaxed) != 0; }

private:
  static void record(int) noexcept { requested_.store(1, std::memory_order_relaxed); }

  static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
  inline static constinit std::atomic<std::sig_atomic_t> requested_{0};
  struct sigaction previous_{};
};

}
