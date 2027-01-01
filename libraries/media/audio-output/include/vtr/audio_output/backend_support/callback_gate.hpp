// Atomic callback admission for hosted audio backends.
#pragma once

#include <atomic>
#include <cstdint>

namespace vtr::audio_output::backend_support {

// begin() is the callback-start linearization point. A stop racing with it either closes an
// idle gate first, or observes one already admitted callback and closes the next admission.
class callback_gate {
public:
  void reset() noexcept { state_.store(state::open, std::memory_order_release); }

  [[nodiscard]] bool begin() noexcept {
    state expected = state::open;
    return state_.compare_exchange_strong(expected, state::active, std::memory_order_acq_rel,
                                          std::memory_order_acquire);
  }

  void end() noexcept {
    state current = state_.load(std::memory_order_acquire);
    while (current == state::active || current == state::stopping_active) {
      const state next = current == state::active ? state::open : state::stopping;
      if (state_.compare_exchange_weak(current, next, std::memory_order_acq_rel,
                                       std::memory_order_acquire))
        return;
    }
  }

  void request_stop() noexcept {
    state current = state_.load(std::memory_order_acquire);
    while (current == state::open || current == state::active) {
      const state next = current == state::open ? state::stopping : state::stopping_active;
      if (state_.compare_exchange_weak(current, next, std::memory_order_acq_rel,
                                       std::memory_order_acquire))
        return;
    }
  }

private:
  enum class state : std::uint8_t { open, active, stopping, stopping_active };
  std::atomic<state> state_{state::open};
};

} // namespace vtr::audio_output::backend_support
