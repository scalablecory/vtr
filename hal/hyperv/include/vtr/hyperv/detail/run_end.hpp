// How one guest::run (guest.hpp) ends: from what happened, told in its order, to what the machine
// does next and what the caller hears. Values alone, so that its rules are a table
// (tests/hyperv_run_end_test.cpp).
#pragma once

#include <cstdint>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::detail {

// How long a host may take to let this machine go when it is known to be silent, or when somebody
// waits to hear why the program failed.
inline constexpr time::duration hurried_leave = time::seconds(1);
// And otherwise: it may flush its disks first. The bus's own bound comes before this one
// (vmbus_config::unload_timeout).
inline constexpr time::duration whole_leave = time::seconds(200);

// What the caller of run() gets.
enum class run_gives : std::uint8_t { result, wish, failure };

class run_end {
public:
  // A run begins. How the last one left the bus is remembered.
  constexpr void begin() noexcept {
    well_ = silent_ = lent_ = false;
    trouble_ = nullptr;
  }

  // --- what happened --------------------------------------------------------------------
  // The program returned. For one that failed, or could not begin, this is not called.
  constexpr void program_returned() noexcept { well_ = true; }
  // The work of a device beside the program, or its stop, failed in a way of its own.
  constexpr void device_failed() noexcept { trouble_ = describe(guest_error::device_failed); }
  // A wait for the host was in vain a moment ago.
  constexpr void host_is_silent() noexcept { silent_ = true; }
  // The host has memory that somebody needs back, and only the leave brings it.
  constexpr void memory_is_lent() noexcept { lent_ = true; }
  // The leave is over: the host let the machine go, or it did not, and `why_not` says why.
  constexpr void left() noexcept { behind_ = false; }
  constexpr void not_left(const char* why_not) noexcept {
    behind_ = true;
    in_vain_ = silent_ || well_ || lent_;
    trouble_ = why_not;
  }
  // A wish is given in place of this failure of the program's.
  constexpr void program_failed(const char* why) noexcept { trouble_ = why; }

  // --- what follows ---------------------------------------------------------------------
  [[nodiscard]] constexpr bool returned() const noexcept { return well_; }
  // Whether the next device is asked for its memory before the leave: not if the host is silent,
  // and not while somebody waits to hear why the program failed.
  [[nodiscard]] constexpr bool stops_devices() const noexcept { return well_ && !silent_; }
  [[nodiscard]] constexpr time::duration leave_within() const noexcept {
    return lent_ || stops_devices() ? whole_leave : hurried_leave;
  }
  // Whether the host has not said yes to the last leave; and how long the next run waits for that:
  // only briefly when the host had time enough, or did not answer anything else either.
  [[nodiscard]] constexpr bool behind() const noexcept { return behind_; }
  [[nodiscard]] constexpr time::duration made_up_within() const noexcept {
    return in_vain_ ? hurried_leave : whole_leave;
  }
  // `wish`: the host has our yes to one, and the caller takes it.
  [[nodiscard]] constexpr run_gives gives(bool wish) const noexcept {
    return well_ ? run_gives::result : wish ? run_gives::wish : run_gives::failure;
  }
  // The last thing that went wrong beside what run() gives; null when nothing did.
  [[nodiscard]] constexpr const char* trouble() const noexcept { return trouble_; }

private:
  const char* trouble_ = nullptr;
  bool well_ = false, silent_ = false, lent_ = false; // of this run
  bool behind_ = false, in_vain_ = false; // of the last leave; the second counts with the first
};

} // namespace vtr::hyperv::detail
