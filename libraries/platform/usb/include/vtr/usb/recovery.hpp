// Keeping a CDC-ECM function up across USB losses (review P13BU-11): the device detached
// from the root port or a hub port, the port disabled, the hub in front of it gone. The
// supervisor takes any USB Ethernet device with ecm_device's recovery interface (the
// LAN95xx's, hal/lan95xx, behind hub_path with its finder); the paths' ECM wording below
// stands for the function that device takes.
//
// A path says where the function is and brings it up from nothing: `root_path` (the
// function on the controller's root port) here, `hub_path` (behind a hub on the root port)
// in hub_path.hpp. Each has
//   attach(scratch, stop): resets the root port, enumerates what is there (the hub and
//     its ports first, for hub_path) and returns the ECM function of the device it found,
//     which is then function(); the errors of reset_root_port, enumerate and the reads;
//   present(stop): whether the device attach() found is still there (the root port
//     connected and enabled; for hub_path also its hub port's status, connected, enabled
//     and no connection change);
//   function(): the enumerated device (it stays where it is: the ECM driver's pipes point
//     into it).
// Every attach() starts from the root port's reset, so whatever was on the bus before
// (another device, one that kept an address) is reset with it.
//
// `supervisor` (also named ecm_supervisor) watches a running ecm_device every `check_period` (250
// ms): when the device reports gone() (a transfer failed with not_connected) or the path is not
// present(), it detaches the device (every transfer in flight completes first, so no
// buffer is reused before its terminal completion; detach() again after retry_period if
// they have not), then attaches the path and starts the device again until it comes up,
// retry_period (1 s) after each failed attempt. The link goes down at the detach and up
// at the start (ecm_device::link_changed). A function that comes back with another MAC
// address or segment size is refused by start() (address_unavailable) and tried again at
// the next attempt: the device stays down until the original function is back. Nothing
// here spins: each failure waits out retry_period, each wait has a timer (io::pause_until;
// arming one cannot fail, decision 0093).
//
// Coroutine frames: run() holds its own while it runs. An attempt, the path's attach() in it and
// the device's start() after that each take a frame when they are called and free it when they
// end, the largest of a bring-up. A refused frame (vtr::out_of_space) ends no watch: the check,
// the detach or the attempt is made again after its wait (`no_memory`). attempt(), called
// alone, throws it.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>

namespace vtr::usb::cdc {

// The ECM function of enumerated device `d`: its configurations read into `scratch` in
// turn until one has it (find_ecm). unsupported if none has; not_connected, timed_out or
// canceled if a read failed so (the rest are not tried).
template <host_controller H, io::timer_service T>
task<io::result<ecm_function>> find_function(H& h, T& timers, device& d, vtr::lease& scratch,
                                             io::cancel_token stop) {
  for (std::uint8_t i = 0; i < d.descriptor.configurations; ++i) {
    auto r = co_await read_configuration(h, timers, d, i, scratch, stop);
    if (!r) {
      if (r.error() == io::error::not_connected || r.error() == io::error::timed_out ||
          r.error() == io::error::canceled)
        co_return std::unexpected(r.error());
      continue;
    }
    if (auto f = find_ecm(scratch.bytes()))
      co_return *f;
  }
  co_return std::unexpected(io::error::unsupported);
}

// find_function as hub_path's function finder.
struct ecm_finder {
  using function_type = ecm_function;
  template <host_controller H, io::timer_service T>
  static task<io::result<ecm_function>> find(H& h, T& timers, device& d, vtr::lease& scratch,
                                             io::cancel_token stop) {
    return find_function(h, timers, d, scratch, stop);
  }
};

// The function on the root port, at address 1.
template <host_controller H, io::timer_service T>
  requires root_hub<H>
class root_path {
public:
  static constexpr std::uint8_t address = 1;

  root_path(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {}
  root_path(const root_path&) = delete;
  root_path& operator=(const root_path&) = delete;

  [[gnu::noinline]] task<io::result<ecm_function>> attach(vtr::lease& scratch,
                                                          io::cancel_token stop) {
    auto spd = co_await reset_root_port(*h_, *timers_, stop);
    if (!spd)
      co_return std::unexpected(spd.error());
    if (auto r = co_await enumerate(*h_, *timers_, *spd, address, scratch, dev_, stop); !r)
      co_return std::unexpected(r.error());
    co_return co_await find_function(*h_, *timers_, dev_, scratch, stop);
  }
  task<bool> present(io::cancel_token) {
    const port_status p = h_->port();
    co_return p.connected&& p.enabled;
  }
  [[nodiscard]] device& function() noexcept { return dev_; }

private:
  H* h_;
  T* timers_;
  device dev_{};
};

struct supervisor_stats {
  std::uint64_t losses = 0;          // the function found gone or not present
  std::uint64_t recoveries = 0;      // brought up again
  std::uint64_t failed_attempts = 0; // attach or start failed (then retry_period)
  std::uint64_t detach_timeouts = 0; // transfers still in flight at detach's limit
  std::uint64_t no_scratch = 0;      // attempts without a scratch lease (pool empty)
  std::uint64_t no_memory = 0;       // checks, detaches and attempts refused a coroutine frame
};

inline constexpr time::duration supervisor_check_period = time::milliseconds(250);
inline constexpr time::duration supervisor_retry_period = time::seconds(1);

// Nic: an ecm_device, or another USB Ethernet device with the same recovery interface
// (lan95xx::device): ready(), gone(), detach(stop) and start(function(), the path's
// function, scratch lease, stop); the path's attach() gives what its start() takes. Path:
// root_path or hub_path (with that device's finder). Pool: anything whose try_acquire()
// gives a lease (empty when none is free), of at least 256 bytes and room for the
// function's configuration in whole control packets (a scratch lease per attempt).
template <class Nic, class Path, io::timer_service T, class Pool>
class supervisor {
public:
  supervisor(Nic& nic, Path& path, T& timers, Pool& pool) noexcept
      : nic_(&nic), path_(&path), timers_(&timers), pool_(&pool) {}
  supervisor(const supervisor&) = delete;
  supervisor& operator=(const supervisor&) = delete;

  // One bring-up: the path attached and the device started on what it found.
  [[gnu::noinline]] task<io::result<void>> attempt(io::cancel_token stop) {
    vtr::lease scratch = pool_->try_acquire();
    if (scratch.empty()) {
      ++stats_.no_scratch;
      co_return std::unexpected(io::error::no_buffer_space);
    }
    // The two steps in frames of their own, one after the other: Clang may make tasks that are
    // awaited where they are called a part of this one.
    auto attached = path_->attach(scratch, stop);
    auto f = co_await std::move(attached);
    if (!f) {
      last_error_ = f.error();
      co_return std::unexpected(f.error());
    }
    auto started = nic_->start(path_->function(), *f, std::move(scratch), stop);
    auto r = co_await std::move(started);
    if (!r)
      last_error_ = r.error();
    co_return r;
  }

  // Watches the device and brings it back after each loss, until `stop`. A device that is
  // not running when this starts (its bring-up failed) is brought up as after a loss.
  task<void> run(io::cancel_token stop) {
    while (!stop.requested()) {
      co_await pause(check_period, stop);
      if (stop.requested())
        break;
      bool there = nic_->ready() && !nic_->gone();
      try {
        if (there)
          there = co_await path_->present(stop);
      } catch (const vtr::out_of_space&) { // not known: asked again at the next check
        refused_frame();
      }
      if (there)
        continue;
      if (stop.requested())
        break;
      ++stats_.losses;
      // Teardown: nothing of the lost function is reused before it has completed.
      for (;;) {
        try {
          if (co_await nic_->detach(stop))
            break;
          ++stats_.detach_timeouts;
        } catch (const vtr::out_of_space&) { // it did nothing
          refused_frame();
        }
        if (stop.requested())
          co_return;
        co_await pause(retry_period, stop);
      }
      // Reconnect: from the root port's reset, until the function is up again.
      while (!stop.requested()) {
        bool up = false;
        try {
          // Not in this frame, which is there all the time.
          task<io::result<void>> work = attempt(stop);
          const io::result<void> r = co_await std::move(work);
          up = r.has_value();
        } catch (const vtr::out_of_space&) {
          refused_frame();
        }
        if (up) {
          ++stats_.recoveries;
          break;
        }
        ++stats_.failed_attempts;
        co_await pause(retry_period, stop);
      }
    }
  }

  time::duration check_period = supervisor_check_period;
  time::duration retry_period = supervisor_retry_period;
  [[nodiscard]] const supervisor_stats& stats() const noexcept { return stats_; }
  // The error of the last failed attempt (attach or start); no_buffer_space after a coroutine
  // frame was refused.
  [[nodiscard]] io::error last_error() const noexcept { return last_error_; }

private:
  void refused_frame() noexcept {
    ++stats_.no_memory;
    last_error_ = io::error::no_buffer_space;
  }
  // The wait after a check or a failure (io::pause_until: ends at `d` or on `stop`).
  auto pause(time::duration d, io::cancel_token stop) noexcept {
    return io::pause_until(*timers_, timers_->now() + d, stop);
  }

  Nic* nic_;
  Path* path_;
  T* timers_;
  Pool* pool_;
  supervisor_stats stats_{};
  io::error last_error_ = io::error::closed;
};

// The supervisor's name from when it kept CDC-ECM functions only.
template <class Nic, class Path, class T, class Pool>
using ecm_supervisor = supervisor<Nic, Path, T, Pool>;

} // namespace vtr::usb::cdc
