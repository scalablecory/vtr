// The case of stream_contract.hpp about a read that waits while its own end writes, many times
// and with every level and form. A server that reads for its next request while it answers
// this one leans on it. That header's comment states the fixture.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/detail/stream_cancel_cases.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing::stream_cases {

// More than any stream has places for what is under way, and over 64 KiB together: more than
// a window or a socket's buffer holds, so some of the writes wait too.
inline constexpr unsigned writes_beside_a_read = 96;

constexpr std::uint32_t size_beside(unsigned number) noexcept { return 1 + number * 389 % 1500; }
constexpr std::byte byte_beside(std::size_t at) noexcept {
  return static_cast<std::byte>((31 + at) * 2654435761u >> 24);
}

// What the waiting read ended with, once it has.
using read_end = std::optional<completion<std::size_t>>;

template <class S>
vtr::task<void> read_beside(S& from, vtr::lease into, cancel_token stop, read_end& ended) {
  ended.emplace(co_await from.read(std::move(into), stop));
}

// The writes: io::more, io::write and io::flush by turns, every second one owned, the last
// flushed. None ends the read, to which nobody has sent anything.
template <class F, class S>
vtr::task<void> write_beside(F& fixture, S& to, const read_end& ended, report& rep) {
  std::size_t sent = 0;
  for (unsigned number = 0; number < writes_beside_a_read; ++number) {
    const std::uint32_t size = size_beside(number);
    auto out = fixture.buffer();
    for (std::byte& each : out.append(size))
      each = byte_beside(sent++);
    const write_mode modes[] = {io::more, io::write, io::flush};
    const bool last = number + 1 == writes_beside_a_read;
    const write_mode mode = last ? write_mode(io::flush) : modes[number % 3];
    std::size_t taken = 0;
    if (number % 2) {
      const auto done = co_await send_owned(to, std::move(out), {}, mode);
      taken = done.status ? *done.status : 0;
    } else {
      const auto done = co_await write_all(to, std::move(out), {}, mode);
      taken = done.status ? *done.status : 0;
    }
    VTR_CONTRACT(rep, taken == size);
    VTR_CONTRACT(rep, !ended.has_value());
  }
}

// The other end: takes all that was written, and only then does `next`: it answers, or the
// read is canceled.
template <class F, class S>
vtr::task<void> take_then(F& fixture, S& side, vtr::task<void> next, const read_end& ended,
                          report& rep) {
  std::size_t total = 0, got = 0;
  for (unsigned number = 0; number < writes_beside_a_read; ++number)
    total += size_beside(number);
  while (got < total) {
    const auto in = co_await side.read(fixture.buffer());
    VTR_CONTRACT(rep, in.status && *in.status > 0);
    for (const std::byte each : in.buffer.bytes())
      VTR_CONTRACT(rep, each == byte_beside(got++));
  }
  VTR_CONTRACT(rep, got == total);
  VTR_CONTRACT(rep, !ended.has_value());
  co_await std::move(next);
}

template <class F, class S>
vtr::task<void> send_text(F& fixture, S& to, std::string_view text, report& rep) {
  auto out = fixture.buffer();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  const auto done = co_await write_all(to, std::move(out), {}, io::flush);
  VTR_CONTRACT(rep, done.status.has_value());
}

// The read's lease holds bytes already, as a server's holds the request that it answers: they
// stay as they are, and what comes stands behind them.
template <class F>
vtr::lease half_full(F& fixture) {
  auto held = fixture.buffer();
  std::memcpy(held.append(4).data(), "held", 4);
  return held;
}
inline bool holds(const vtr::lease& it, std::string_view text) noexcept {
  return it.size() == text.size() && std::memcmp(it.bytes().data(), text.data(), text.size()) == 0;
}

// A read waits through many writes of its own end. It ends with the first bytes that the peer
// sends after them, or at its cancellation, and never before; the writes arrive whole and in
// order beside it; and a read after the canceled one misses nothing.
template <class F>
vtr::task<void> read_through_writes(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  read_end answered;
  co_await vtr::when_all(
      read_beside(a, half_full(fixture), {}, answered), write_beside(fixture, a, answered, rep),
      take_then(fixture, b, send_text(fixture, b, "answer", rep), answered, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, answered->status && *answered->status > 0);
  VTR_CONTRACT(rep, answered->buffer.size() == 4 + *answered->status); // what it says it read
  co_await read_exact(a, answered->buffer, 10, rep);                   // it may come in parts
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, holds(answered->buffer, "heldanswer"));

  read_end canceled;
  cancel_source stop;
  co_await vtr::when_all(read_beside(a, half_full(fixture), stop.token(), canceled),
                         write_beside(fixture, a, canceled, rep),
                         take_then(fixture, b, cancel_now(stop), canceled, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, !canceled->status.has_value());
  VTR_CONTRACT(rep, canceled->status.error() == error::canceled);
  VTR_CONTRACT(rep, holds(canceled->buffer, "held"));
  co_await send_text(fixture, b, "more", rep);
  co_await read_exact(a, canceled->buffer, 8, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, holds(canceled->buffer, "heldmore"));
  a.close();
  b.close();
}

} // namespace vtr::io::testing::stream_cases
