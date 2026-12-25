// A host's busy share: how much of the core's time its run loop spends outside the idle
// source's wait (on the UEFI host, the halt until an interrupt or the next timer). The UEFI
// host's run_services runs its loop over timed_idle, which adds each wait's length to the
// meter, only for a service set that asks (`measures_busy`: one with web::zoned_display,
// whose status bar shows the share); a set that does not links none of it. busy_share turns
// the meter into a percentage over the time since its last reading.
//
// One core: the meter is written by the run loop's idle wait and read by the paint task's
// status refresh, both on the boot core, and never during a wait (the refresh runs only while
// the core is awake), so a reading never sees half a wait.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// What timed_idle counts: the waits' total length, and whether a timed loop runs at all (a
// NIC with a run loop of its own, Hyper-V's, leaves it unstarted: its share is unknown).
struct busy_meter {
  std::uint64_t idle_ns = 0;
  bool started = false;
};

// The host's meter: a function-local static, so a program that never asks for it holds none.
inline busy_meter& host_busy_meter() noexcept {
  static busy_meter meter;
  return meter;
}

// `Idle` (an io::blocking_event_source) with each wait timed on `clock` into `meter`, which it
// marks started.
template <io::blocking_event_source Idle>
class timed_idle {
public:
  // `meter` must outlive the object.
  timed_idle(Idle inner, busy_meter& meter, time::clock_ref clock) noexcept
      : inner_(std::move(inner)), meter_(&meter), clock_(clock) {
    meter.started = true;
  }
  bool poll() noexcept { return inner_.poll(); }
  void wait(time::instant deadline) noexcept {
    const time::instant from = clock_.now();
    inner_.wait(deadline);
    const time::duration idle = clock_.now() - from;
    meter_->idle_ns += idle.ns > 0 ? static_cast<std::uint64_t>(idle.ns) : 0;
  }

private:
  Idle inner_;
  busy_meter* meter_;
  time::clock_ref clock_;
};

// The share of the time since the last reading that the core was not idle, as a whole
// percentage (rounded to the nearest, at most 100); nullopt for the first reading, for one
// with no time since the last, and while no timed loop runs.
class busy_share {
public:
  std::optional<std::uint8_t> read(const busy_meter& meter, time::instant now) noexcept {
    if (!meter.started)
      return std::nullopt;
    const bool first = !read_;
    const std::int64_t span = (now - at_).ns;
    const std::uint64_t idle = meter.idle_ns - idle_at_;
    read_ = true;
    at_ = now;
    idle_at_ = meter.idle_ns;
    if (first || span <= 0)
      return std::nullopt;
    const auto whole = static_cast<std::uint64_t>(span);
    const std::uint64_t busy = idle >= whole ? 0 : whole - idle;
    return static_cast<std::uint8_t>((busy * 100 + whole / 2) / whole);
  }

private:
  bool read_ = false;         // a reading was taken
  time::instant at_{};        // when, by the paint task's clock
  std::uint64_t idle_at_ = 0; // the meter's idle total then
};

} // namespace vtr::web_host
