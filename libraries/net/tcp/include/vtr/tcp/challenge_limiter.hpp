// The budget of challenge ACKs a stack's connections share (RFC 5961 section 7). The same in
// every feature build of tcp, so outside its inline namespace. Single core, no allocation.
#pragma once

#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::tcp {

// Limits challenge ACKs across all connections of a stack (RFC 5961 section 7). Each
// `window` (one second by default) holds `per_window` challenge ACKs; both are tunable, as
// section 7 asks. `jitter`, if set, varies the budget of each window (the shared counter is
// otherwise a side channel, CVE-2016-5696).
class challenge_limiter {
public:
  unsigned per_window = 10;
  time::duration window = time::seconds(1);
  std::uint32_t (*jitter)(void* ctx, std::uint32_t bound) noexcept = nullptr;
  void* jitter_ctx = nullptr;
  std::uint64_t allowed = 0, suppressed = 0;

  bool allow(time::instant now) noexcept {
    if (now >= window_end_) {
      window_end_ = now + window;
      budget_ = per_window;
      if (jitter && per_window > 1) // uniform in [per_window/2, per_window*3/2)
        budget_ = per_window / 2 + jitter(jitter_ctx, per_window);
    }
    if (budget_ == 0) {
      ++suppressed;
      return false;
    }
    --budget_;
    ++allowed;
    return true;
  }

private:
  time::instant window_end_{};
  unsigned budget_ = 0;
};

} // namespace vtr::tcp
