// Serializes callback admission with a stop request.
#pragma once

#include <atomic>
#include <mutex>
#include <span>
#include <vtr/audio_output/output.hpp>

namespace vtr::audio_output::detail {

// Admission linearizes while invoke holds the mutex and reads stopping_. The backend keeps the
// mutex through the callback, so a stop request is visible before waiting on it and no later
// callback can pass the gate even if the worker reacquires the mutex first.
class callback_gate {
public:
  void reset() noexcept {
    const std::lock_guard lock(mutex_);
    stopping_.store(false, std::memory_order_release);
  }

  void request_stop() noexcept {
    stopping_.store(true, std::memory_order_release);
    const std::lock_guard lock(mutex_);
  }

  [[nodiscard]] bool invoke(callback render, std::span<float> block) noexcept {
    const std::lock_guard lock(mutex_);
    if (stopping_.load(std::memory_order_acquire))
      return false;
    render.render(render.context, block);
    return true;
  }

private:
  std::mutex mutex_;
  std::atomic<bool> stopping_{false};
};

} // namespace vtr::audio_output::detail
