// A flash::device's operations with their endings kept as values, for the contract suite
// (contract.hpp, which says what a fixture has) and a device's own tests: a throw is
// recorded, so a test checks it after the handler has ended.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/io/testing/thrown.hpp>

namespace vtr::flash::testing {

// How an operation ended: one of completed, canceled and a throw, or none of them when it
// returned another value or lost its lease.
struct ending {
  bool completed = false, canceled = false;
  io::testing::caught threw;
};

// The byte `filled` writes.
inline constexpr std::byte filler{0x3c};

// A buffer of the fixture's holding `bytes` bytes of `filler`.
template <class Fixture>
vtr::lease filled(Fixture& fixture, std::uint32_t bytes) {
  vtr::lease data = fixture.buffer();
  if (bytes != 0)
    std::ranges::fill(data.append(bytes), filler);
  return data;
}

// Each runs the operation on the fixture's device and records its ending in `out`.
template <class Fixture>
vtr::task<void> erase_into(Fixture& fixture, std::uint64_t offset, std::uint64_t bytes,
                           io::cancel_token token, ending& out) {
  try {
    const auto done = co_await fixture.device().erase(offset, bytes, token);
    out.completed = done.has_value();
    out.canceled = !done && done.error() == io::error::canceled;
  } catch (const vtr::failure& failed) {
    out.threw = {io::testing::kind_of(failed), failed.code()};
  }
}
template <class Fixture>
vtr::task<void> program_into(Fixture& fixture, std::uint64_t offset, vtr::lease data,
                             io::cancel_token token, ending& out) {
  const std::uint32_t held = data.size();
  try {
    const auto done = co_await fixture.device().program(offset, std::move(data), token);
    const bool lease_back = !done.buffer.empty() && done.buffer.size() == held;
    out.completed = done.status && *done.status == held && lease_back;
    out.canceled = !done.status && done.status.error() == io::error::canceled && lease_back;
  } catch (const vtr::failure& failed) {
    out.threw = {io::testing::kind_of(failed), failed.code()};
  }
}
template <class Fixture>
vtr::task<void> read_into(Fixture& fixture, std::uint64_t offset, std::uint32_t bytes,
                          vtr::lease into, io::cancel_token token, ending& out) {
  const std::uint32_t held = into.size();
  try {
    const auto done = co_await fixture.device().read(offset, bytes, std::move(into), token);
    out.completed = done.status && *done.status == bytes && done.buffer.size() == held + bytes;
    out.canceled = !done.status && done.status.error() == io::error::canceled &&
                   !done.buffer.empty() && done.buffer.size() == held;
  } catch (const vtr::failure& failed) {
    out.threw = {io::testing::kind_of(failed), failed.code()};
  }
}

// For when_all beside an operation: cancels it once it has started.
inline vtr::task<void> cancel_now(io::cancel_source& source) {
  source.request_cancel();
  co_return;
}

} // namespace vtr::flash::testing
