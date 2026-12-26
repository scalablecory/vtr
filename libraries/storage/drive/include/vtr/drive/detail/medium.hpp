// What a drive asks its device about the medium: to find it, and, for changed(), whether another
// one was put in.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <type_traits>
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

// What a drive remembers of the medium for changed(); nothing over a device that does not tell.
template <class D>
struct medium_seen {
  void opened(const D&) noexcept {}
  void told_of(std::uint32_t) noexcept {}
  void closed() noexcept {}
  static constexpr bool replaced = false;
};
template <tells_of_medium D>
struct medium_seen<D> {
  std::uint32_t told = 0;      // the last one that changed() told
  std::uint32_t opened_on = 0; // the one that the volume was mounted from
  bool replaced = false;       // the drive is open, and changed() has told another one since

  void opened(const D& device) noexcept {
    opened_on = device.medium_sign().value_or(0);
    replaced = false;
  }
  void told_of(std::uint32_t sign) noexcept { replaced = opened_on != 0 && opened_on != sign; }
  void closed() noexcept {
    opened_on = 0;
    replaced = false;
  }
};

} // namespace vtr::drive::detail
