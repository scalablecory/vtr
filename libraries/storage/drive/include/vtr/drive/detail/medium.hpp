// What a drive asks its device about the medium: to find it, whether it was away since the volume
// was mounted, and, for changed(), whether another one was put in.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/drive/detail/cause.hpp>
#include <vtr/drive/error.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::drive::detail {

// A device that can look for its medium: `task<io::result<void>> find_medium(cancel_token)`.
template <class D>
concept finds_medium = requires(D& device) {
  { device.find_medium(io::cancel_token{}) } -> std::same_as<task<io::result<void>>>;
};
// One whose medium nobody can change, and that says so.
template <class D>
concept keeps_medium = requires { requires D::medium_stays; };

// One that knows without a request whether a medium is there. medium_sign() is 0 without one, and
// with one a number that is another for each that is put in; nothing when this device cannot tell
// after all. timers() is the io::timer_service that it uses itself.
template <class D>
concept tells_of_medium = requires(const D& device) {
  { device.medium_sign() } -> std::same_as<std::optional<std::uint32_t>>;
  requires io::timer_service<std::remove_reference_t<decltype(device.timers())>>;
};

// One that goes on by itself with a medium that was away, and counts how often it has found one:
// while medium_finds() stays the same, the medium was not away before the last request. A device
// with neither this nor medium_sign() has to fail each request on a medium that was away with
// not_connected, not_found or closed, until find_medium().
template <class D>
concept counts_medium = requires(const D& device) {
  { device.medium_finds() } -> std::same_as<std::uint32_t>;
};

// Whether nobody but a request to the device finds out that the medium was away.
template <class D>
[[nodiscard]] bool has_to_be_asked(const D& device) noexcept {
  if constexpr (counts_medium<D> && tells_of_medium<D>)
    return !device.medium_sign().has_value();
  return counts_medium<D>;
}

// The number of the medium that the device has now: another one after it was away. 0: there is
// none, or this device has no numbers. A device with both has both in it, the wire's in the lower
// half: a wire can be tied to ground, and then says of each card that it is the first.
template <class D>
using medium_number_of =
    std::conditional_t<tells_of_medium<D> && counts_medium<D>, std::uint64_t, std::uint32_t>;
template <class D>
[[nodiscard]] medium_number_of<D> medium_number(const D& device) noexcept {
  std::uint32_t sign = 0;
  if constexpr (tells_of_medium<D>) {
    const std::optional<std::uint32_t> told = device.medium_sign();
    if (told == 0u)
      return 0;
    sign = told.value_or(0);
  }
  if constexpr (counts_medium<D> && tells_of_medium<D>)
    return std::uint64_t{device.medium_finds()} << 32 | sign;
  else if constexpr (counts_medium<D>)
    return device.medium_finds();
  return sign;
}

// How often changed() looks. A card is told when two looks in a row found the same: its contacts
// bounce while it slides in.
inline constexpr time::duration look_period = time::milliseconds(250);

// Waits for a medium whose sign is not `told`, which it then becomes. False: `stop` was requested.
// Throws no_card_detect.
template <tells_of_medium D>
task<bool> next_medium(const D& device, std::uint32_t& told, io::cancel_token stop) {
  std::uint32_t before = 0;
  while (!stop.requested()) {
    const std::optional<std::uint32_t> sign = device.medium_sign();
    if (!sign)
      raise_by_code(error::no_card_detect);
    if (*sign == 0)
      told = 0; // the same card may come back
    else if (*sign == before && *sign != told) {
      told = *sign;
      co_return true;
    }
    before = *sign;
    auto& timers = device.timers();
    co_await io::pause_until(timers, timers.now() + look_period, stop);
  }
  co_return false;
}

// What a drive remembers of the medium; nothing over a device without numbers.
template <class D>
struct medium_seen {
  void opened(const D&) noexcept {}
  // Whether the device's last answer was from that medium.
  static constexpr bool is_same(const D&) noexcept { return true; } // another one fails requests
  // The same, over calls: false also when the device cannot say it.
  static constexpr bool is_known(const D&) noexcept { return keeps_medium<D>; }
};
template <class D>
  requires counts_medium<D> && (!tells_of_medium<D>)
struct medium_seen<D> {
  std::uint32_t opened_on = 0; // the number of the one that the volume was mounted from

  void opened(const D& device) noexcept { opened_on = medium_number(device); }
  bool is_same(const D& device) const noexcept { return opened_on == medium_number(device); }
  bool is_known(const D& device) const noexcept { return opened_on != 0 && is_same(device); }
};
template <tells_of_medium D>
struct medium_seen<D> {
  medium_number_of<D> opened_on = 0; // the number of the one that the volume was mounted from
  std::uint32_t told = 0;            // the last one that changed() told
  std::uint8_t waiting = 0;          // how many coroutines wait in changed()

  // In the frame of changed(): it waits.
  struct waiter {
    explicit waiter(medium_seen& seen) noexcept : in(&seen) { ++in->waiting; }
    waiter(const waiter&) = delete;
    waiter& operator=(const waiter&) = delete;
    ~waiter() { --in->waiting; }
    medium_seen* in;
  };
  void must_not_wait() const noexcept {
    if (waiting != 0)
      vtr::panic("a drive was destroyed while changed() waits: stop it first");
  }

  void opened(const D& device) noexcept { opened_on = medium_number(device); }
  bool is_same(const D& device) const noexcept { return opened_on == medium_number(device); }
  bool is_known(const D& device) const noexcept { return opened_on != 0 && is_same(device); }
};

} // namespace vtr::drive::detail
