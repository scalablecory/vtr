// Why a step of a drive did not work, as a value: the steps clean up behind themselves, which
// no handler can (a handler does not suspend), and the public call throws at its end.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>
#include <vtr/drive/error.hpp>
#include <vtr/io/block.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive::detail {

// `Volume`: the file system's error type.
template <library_error Volume>
struct cause {
  enum class origin : std::uint8_t { none, memory, device, drive, table, volume };
  origin from = origin::none;
  std::uint8_t code = 0;

  constexpr cause() noexcept = default;
  // NOLINTBEGIN(google-explicit-constructor): a step returns the error as it is
  constexpr cause(errc why) noexcept
      : from(origin::device), code(static_cast<std::uint8_t>(why)) {}
  constexpr cause(error why) noexcept : from(origin::drive), code(static_cast<std::uint8_t>(why)) {}
  constexpr cause(partition::error why) noexcept
      : from(origin::table), code(static_cast<std::uint8_t>(why)) {}
  constexpr cause(Volume why) noexcept
      : from(origin::volume), code(static_cast<std::uint8_t>(why)) {}
  // NOLINTEND(google-explicit-constructor)
  static constexpr cause no_memory() noexcept {
    cause c;
    c.from = origin::memory;
    return c;
  }

  // Whether there is one.
  explicit constexpr operator bool() const noexcept { return from != origin::none; }
  constexpr bool operator==(const cause&) const noexcept = default;
};

// What a step gives, or why not.
template <class T, library_error Volume>
using step_result = std::expected<T, cause<Volume>>;

// Throws the kind that goes with the error's errc.
template <library_error E>
[[noreturn, gnu::cold, gnu::noinline]] void raise_by_code(E why) {
  switch (to_errc(why)) {
  case errc::io_failure:
  case errc::not_connected:
    raise<io_failure>(why);
  case errc::malformed:
    raise<malformed_data>(why);
  case errc::no_space:
    raise<out_of_space>(why);
  case errc::not_found:
  case errc::exists:
  case errc::not_empty:
  case errc::read_only:
  case errc::closed:
    raise<state_conflict>(why);
  default:
    raise<vtr::invalid_argument>(why);
  }
}

template <library_error Volume>
[[noreturn, gnu::cold, gnu::noinline]] void raise_cause(cause<Volume> why) {
  using origin = typename cause<Volume>::origin;
  switch (why.from) {
  case origin::device:
    io::raise_block_failure(static_cast<errc>(why.code));
  case origin::drive:
    raise_by_code(static_cast<error>(why.code));
  case origin::table:
    raise_by_code(static_cast<partition::error>(why.code));
  case origin::volume:
    raise_by_code(static_cast<Volume>(why.code));
  case origin::none:
  case origin::memory:
    break;
  }
  raise<out_of_space>(errc::no_buffer_space);
}

} // namespace vtr::drive::detail
