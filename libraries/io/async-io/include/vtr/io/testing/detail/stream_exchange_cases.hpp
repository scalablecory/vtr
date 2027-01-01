// The cases of stream_exchange_contract.hpp, whose header comment states the fixture.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/send_ring.hpp>

namespace vtr::io::testing::exchange_cases {

// The byte at offset `at` of what a case with `seed` writes; readers check it.
constexpr std::byte pattern_byte(std::uint32_t seed, std::size_t at) noexcept {
  return static_cast<std::byte>((seed + at) * 2654435761u >> 24);
}

inline std::span<const std::byte> text(std::string_view chars) noexcept {
  return {reinterpret_cast<const std::byte*>(chars.data()), chars.size()};
}

// Whether a write succeeded: `written(co_await w)` (GCC 14 refuses
// `(co_await w).has_value()` inside a macro's condition).
inline bool written(const outcome<void>& done) noexcept { return done.has_value(); }

// One operation awaiter of type W kept in place (operations are neither copied nor moved),
// so a coroutine can have several outstanding.
template <class W>
struct op_slot {
  union {
    W op; // while engaged
  };
  bool engaged = false;
  op_slot() noexcept {}
  op_slot(const op_slot&) = delete;
  op_slot& operator=(const op_slot&) = delete;
  ~op_slot() {
    if (engaged)
      op.~W();
  }
  template <class Make>
  W& issue(Make make) {
    ::new (static_cast<void*>(&op)) W(make());
    engaged = true;
    return op;
  }
  void drop() noexcept {
    op.~W();
    engaged = false;
  }
};

template <class S>
using write_of =
    decltype(std::declval<S&>().write(std::span<const std::byte>{}, io::write, cancel_token{}));

// Reads exactly `out.size()` bytes into `out`, whatever buffers they come in.
template <class S>
vtr::task<void> read_into(S& side, std::span<std::byte> out, report& rep) {
  std::size_t got = 0;
  while (got < out.size()) {
    outcome<vtr::lease> in = co_await side.read();
    VTR_CONTRACT(rep, in.has_value());
    VTR_CONTRACT(rep, !in->empty()); // not the end yet
    VTR_CONTRACT(rep, in->size() <= out.size() - got);
    std::memcpy(out.data() + got, in->bytes().data(), in->size());
    got += in->size();
  }
}

// Reads `total` bytes and checks them against the pattern of `seed`.
template <class S>
vtr::task<void> read_pattern(S& side, std::size_t total, std::uint32_t seed, report& rep) {
  std::size_t got = 0;
  while (got < total) {
    outcome<vtr::lease> in = co_await side.read();
    VTR_CONTRACT(rep, in.has_value());
    VTR_CONTRACT(rep, !in->empty());
    VTR_CONTRACT(rep, in->size() <= total - got);
    const auto bytes = in->bytes();
    for (std::size_t i = 0; i < bytes.size(); ++i)
      VTR_CONTRACT(rep, bytes[i] == pattern_byte(seed, got + i));
    got += bytes.size();
  }
}

template <class S>
vtr::task<void> expect_end(S& side, report& rep) {
  outcome<vtr::lease> in = co_await side.read();
  VTR_CONTRACT(rep, in.has_value());
  VTR_CONTRACT(rep, in->empty());
}

// Bytes written one way arrive intact, in buffers the reader then owns; and the other way.
template <class F>
vtr::task<void> transfer(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  const std::size_t free_before = fixture.buffers_free();
  VTR_CONTRACT(rep, written(co_await left.write(text("hello"), io::flush)));
  std::byte in[5];
  co_await read_into(right, in, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, "hello", 5) == 0);
  VTR_CONTRACT(rep, written(co_await right.write(text("abc"), io::flush)));
  std::byte back[3];
  co_await read_into(left, back, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(back, "abc", 3) == 0);
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before); // every received buffer went back
  left.close();
  right.close();
}

// A producer writes slices of a send ring with up to eight writes outstanding, releasing
// each slice when its write completes (in issue order).
template <class S>
vtr::task<void> ring_writer(S& side, std::size_t total, std::uint32_t seed, report& rep) {
  constexpr std::size_t depth = 8;
  static_storage<8192> memory;
  send_ring ring(memory.borrow());
  op_slot<write_of<S>> slots[depth];
  std::size_t sizes[depth] = {};
  std::size_t issued = 0, done = 0, sent = 0;
  while (done < issued || sent < total) {
    if (sent < total && issued - done < depth) {
      const std::size_t size = std::min<std::size_t>(1 + (issued * 389) % 1500, total - sent);
      std::span<std::byte> room = ring.reserve(size);
      if (!room.empty()) {
        for (std::size_t i = 0; i < size; ++i)
          room[i] = pattern_byte(seed, sent + i);
        const std::span<const std::byte> out = ring.commit(size);
        slots[issued % depth].issue([&] { return side.write(out); });
        sizes[issued % depth] = size;
        ++issued;
        sent += size;
        continue;
      }
    }
    auto& oldest = slots[done % depth];
    VTR_CONTRACT(rep, written(co_await oldest.op));
    oldest.drop();
    ring.release(sizes[done % depth]);
    ++done;
  }
  VTR_CONTRACT(rep, ring.used() == 0);
}

// 256 KiB through a send ring arrives complete and in order; every buffer goes back.
template <class F>
vtr::task<void> bulk(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  const std::size_t free_before = fixture.buffers_free();
  constexpr std::size_t total = 256 * 1024;
  co_await vtr::when_all(ring_writer(left, total, 7, rep), read_pattern(right, total, 7, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  left.close();
  right.close();
}

// Writes take their place at the call: two issued before either is awaited arrive in
// issue order, and complete in it, whichever is awaited first.
template <class F>
vtr::task<void> issue_order(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  auto first = left.write(text("first;"));
  auto second = left.write(text("second"));
  VTR_CONTRACT(rep, written(co_await second));
  VTR_CONTRACT(rep, first.await_ready()); // completed no later than the one after it
  VTR_CONTRACT(rep, written(co_await first));
  std::byte in[12];
  co_await read_into(right, in, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, "first;second", 12) == 0);
  left.close();
  right.close();
}

template <class S>
vtr::task<void> write_block(S& side, std::uint32_t seed, std::size_t offset, report& rep) {
  std::byte block[300];
  for (std::size_t i = 0; i < sizeof block; ++i)
    block[i] = pattern_byte(seed, offset + i);
  VTR_CONTRACT(rep, written(co_await side.write(block)));
}

// Writes from several coroutines arrive in the order they were issued.
template <class F>
vtr::task<void> several_writers(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  co_await vtr::when_all(write_block(left, 3, 0, rep), write_block(left, 3, 300, rep),
                         write_block(left, 3, 600, rep), read_pattern(right, 900, 3, rep));
  left.close();
  right.close();
}

// Writes two buffers, outstanding together, and overwrites each as soon as its write
// completed.
template <class S>
vtr::task<void> write_then_scribble(S& side, std::size_t size, report& rep) {
  static_storage<6000> one, two;
  for (std::size_t i = 0; i < size; ++i) {
    one.bytes[i] = pattern_byte(11, i);
    two.bytes[i] = pattern_byte(11, size + i);
  }
  auto first = side.write(std::span<const std::byte>(one.bytes, size));
  auto second = side.write(std::span<const std::byte>(two.bytes, size));
  VTR_CONTRACT(rep, written(co_await first));
  std::memset(one.bytes, 0xee, size);
  VTR_CONTRACT(rep, written(co_await second));
  std::memset(two.bytes, 0xee, size);
}

// The stream touches no byte of a write after the write completed: the reader still
// receives the original bytes of buffers overwritten at their writes' completions.
template <class F>
vtr::task<void> untouched_after_completion(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  constexpr std::size_t size = 6000;
  co_await vtr::when_all(write_then_scribble(left, size, rep),
                         read_pattern(right, 2 * size, 11, rep));
  if (!rep.ok())
    co_return;
  left.close();
  right.close();
}

// io::flush | io::end delivers its bytes, then the end; the other direction goes on,
// and a write after the shutdown throws state_conflict (closed).
template <class F>
vtr::task<void> half_close(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  VTR_CONTRACT(rep, written(co_await left.write(text("last"), io::flush | io::end)));
  std::byte in[4];
  co_await read_into(right, in, rep);
  if (!rep.ok())
    co_return;
  co_await expect_end(right, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT_THROWS(rep, co_await left.write(text("more")), vtr::state_conflict, error::closed);
  VTR_CONTRACT(rep, written(co_await right.write(text("ok"))));
  std::byte back[2];
  co_await read_into(left, back, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(back, "ok", 2) == 0);
  left.close();
  right.close();
}

// An empty write with io::flush | io::end is a shutdown alone.
template <class F>
vtr::task<void> shutdown_alone(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  VTR_CONTRACT(rep, written(co_await left.write({}, io::flush | io::end)));
  co_await expect_end(right, rep);
  left.close();
  right.close();
}

template <class S>
vtr::task<void> read_expect_canceled(S& side, cancel_token token, report& rep) {
  outcome<vtr::lease> in = co_await side.read(token);
  VTR_CONTRACT(rep, !in.has_value());
  VTR_CONTRACT(rep, in.error() == error::canceled);
}
inline vtr::task<void> cancel_now(cancel_source& source) {
  source.request_cancel();
  co_return;
}

// Canceling a pending read loses nothing: it completes canceled, and what arrives after
// is read by the next read whole.
template <class F>
vtr::task<void> cancel_read_local(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  cancel_source source;
  co_await vtr::when_all(read_expect_canceled(right, source.token(), rep), cancel_now(source));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, written(co_await left.write(text("data"))));
  std::byte in[4];
  co_await read_into(right, in, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, "data", 4) == 0);
  left.close();
  right.close();
}

// What a read that waited beside writes ended with, once it has.
using read_end = std::optional<outcome<vtr::lease>>;
template <class S>
vtr::task<void> read_beside(S& side, cancel_token stop, read_end& ended) {
  ended.emplace(co_await side.read(stop));
}

// 96 writes, io::more, io::write and io::flush by turns and the last flushed: over 64 KiB
// together, so some of them wait too. None ends the read, to which nobody has sent anything.
inline constexpr std::size_t writes_beside_a_read = 96, size_beside = 700;
template <class S>
vtr::task<void> write_beside(S& side, const read_end& ended, report& rep) {
  for (std::size_t number = 0; number < writes_beside_a_read; ++number) {
    std::byte block[size_beside];
    for (std::size_t i = 0; i < size_beside; ++i)
      block[i] = pattern_byte(31, number * size_beside + i);
    const write_mode modes[] = {io::more, io::write, io::flush}; // 96 is a multiple of 3
    VTR_CONTRACT(rep, written(co_await side.write(block, modes[number % 3])));
    VTR_CONTRACT(rep, !ended.has_value());
  }
}

// The other end: takes all that was written, and only then does `next`.
template <class S>
vtr::task<void> take_then(S& side, vtr::task<void> next, const read_end& ended, report& rep) {
  co_await read_pattern(side, writes_beside_a_read * size_beside, 31, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, !ended.has_value());
  co_await std::move(next);
}
template <class S>
vtr::task<void> send_text(S& side, std::string_view chars, report& rep) {
  VTR_CONTRACT(rep, written(co_await side.write(text(chars), io::flush)));
}

// A read waits through many writes of its own end. It ends with the first bytes that the peer
// sends after them, or at its cancellation, and never before; the writes arrive whole and in
// order beside it; and a read after the canceled one misses nothing.
template <class F>
vtr::task<void> read_through_writes(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  read_end answered;
  co_await vtr::when_all(read_beside(left, {}, answered), write_beside(left, answered, rep),
                         take_then(right, send_text(right, "!", rep), answered, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, answered->has_value());
  VTR_CONTRACT(rep, (*answered)->size() == 1 && (*answered)->bytes()[0] == std::byte{'!'});

  read_end canceled;
  cancel_source stop;
  co_await vtr::when_all(read_beside(left, stop.token(), canceled),
                         write_beside(left, canceled, rep),
                         take_then(right, cancel_now(stop), canceled, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, !canceled->has_value());
  VTR_CONTRACT(rep, canceled->error() == error::canceled);
  co_await send_text(right, "more", rep);
  if (!rep.ok())
    co_return;
  std::byte in[4];
  co_await read_into(left, in, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, "more", 4) == 0);
  left.close();
  right.close();
}

// With a token canceled before the call, a read completes canceled and a write completes
// canceled with nothing sent and no end, with bytes and without.
template <class F>
vtr::task<void> precanceled(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  cancel_source source;
  source.request_cancel();
  co_await read_expect_canceled(right, source.token(), rep);
  if (!rep.ok())
    co_return;
  for (const write_mode mode : {write_mode(io::more), write_mode(io::flush), io::flush | io::end})
    for (const std::string_view chars : {"never", ""}) {
      outcome<void> never = co_await left.write(text(chars), mode, source.token());
      VTR_CONTRACT(rep, !never.has_value() && never.error() == error::canceled);
    }
  VTR_CONTRACT(rep, written(co_await left.write(text("after"))));
  std::byte in[5];
  co_await read_into(right, in, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, "after", 5) == 0);
  left.close();
  right.close();
}

// A write canceled right after it was issued, between two others: canceled with nothing
// sent, or sent whole; never half.
template <class F>
vtr::task<void> cancel_queued_write(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  cancel_source source;
  auto first = left.write(text("first;"));
  auto middle = left.write(text("middle;"), io::write, source.token());
  source.request_cancel();
  auto last = left.write(text("last"));
  VTR_CONTRACT(rep, written(co_await first));
  outcome<void> ended = co_await middle;
  VTR_CONTRACT(rep, ended.has_value() || ended.error() == error::canceled);
  VTR_CONTRACT(rep, written(co_await last));
  const std::string_view expect = ended ? "first;middle;last" : "first;last";
  std::byte in[17];
  co_await read_into(right, std::span<std::byte>(in, expect.size()), rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, std::memcmp(in, expect.data(), expect.size()) == 0);
  left.close();
  right.close();
}

template <class S>
vtr::task<void> read_expect_closed(S& side, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await side.read(), vtr::state_conflict, error::closed);
}
template <class S>
vtr::task<void> close_now(S& side) {
  side.close();
  co_return;
}

// Awaits a write that close() may have ended: success, or state_conflict (closed).
template <class W>
vtr::task<void> expect_written_or_closed(W& pending, report& rep) {
  error ended{};
  try {
    VTR_CONTRACT(rep, written(co_await pending));
  } catch (const vtr::state_conflict& e) {
    ended = e.code();
  }
  VTR_CONTRACT(rep, ended == error{} || ended == error::closed);
}

// close() ends every outstanding operation with state_conflict (closed), each awaited
// after it: a pending read, and writes issued and not awaited. Operations after it throw
// the same; a second close does nothing. Its received buffers go back.
template <class F>
vtr::task<void> close_ends_outstanding(F& fixture, report& rep) {
  using S = typename F::stream_type;
  static_assert(noexcept(std::declval<S&>().close()));
  auto [left, right] = co_await fixture.connect();
  const std::size_t free_before = fixture.buffers_free();
  co_await vtr::when_all(read_expect_closed(left, rep), close_now(left));
  if (!rep.ok())
    co_return;
  co_await read_expect_closed(left, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT_THROWS(rep, co_await left.write(text("x")), vtr::state_conflict, error::closed);
  left.close();
  right.close();
  // Writes outstanding at close (on a second pair, both ends open).
  auto [writer, other] = co_await fixture.connect();
  auto first = writer.write(text("one"));
  auto second = writer.write(text("two"));
  writer.close();
  other.close();
  co_await expect_written_or_closed(first, rep);
  co_await expect_written_or_closed(second, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
}

// The peer's close: reads end (an empty lease, or a reset thrown as connection_failure),
// and writes soon throw connection_failure (connection_reset).
template <class F>
vtr::task<void> peer_close(F& fixture, report& rep) {
  auto [left, right] = co_await fixture.connect();
  left.close();
  bool reset = false;
  outcome<vtr::lease> in{vtr::lease{}};
  try {
    in = co_await right.read();
  } catch (const vtr::connection_failure& e) {
    reset = e.code() == error::connection_reset;
  }
  VTR_CONTRACT(rep, reset || (in.has_value() && in->empty()));
  bool refused = false;
  for (int i = 0; i < 64 && !refused; ++i) {
    try {
      (void)co_await right.write(text("are you there"), io::flush);
    } catch (const vtr::connection_failure& e) {
      refused = e.code() == error::connection_reset;
    }
  }
  VTR_CONTRACT(rep, refused);
  right.close();
}

// An abort: the peer reads what came before it, then connection_reset, never the end.
template <class F>
vtr::task<void> abort_resets_peer(F& fixture, report& rep) {
  if constexpr (abortable<typename F::stream_type>) {
    auto [left, right] = co_await fixture.connect();
    VTR_CONTRACT(rep, written(co_await left.write(text("data"), io::flush)));
    left.abort();
    std::size_t got = 0;
    error failed{};
    while (failed == error{}) {
      outcome<vtr::lease> in{vtr::lease{}};
      try {
        in = co_await right.read();
      } catch (const vtr::connection_failure& e) {
        failed = e.code();
      }
      if (failed != error{})
        break;
      VTR_CONTRACT(rep, in.has_value());
      VTR_CONTRACT(rep, !in->empty()); // never the end
      got += in->size();
      VTR_CONTRACT(rep, got <= 4);
    }
    VTR_CONTRACT(rep, failed == error::connection_reset);
    right.close();
  }
}

// Panic cases: each ends in a panic when the stream keeps the contract.

// A write dropped unawaited while it is outstanding.
template <class F>
vtr::task<void> abandoned_write(F& fixture, report&) {
  auto [left, right] = co_await fixture.connect();
  static_storage<4096> big;
  {
    auto dropped = left.write(big.bytes);
  }
  left.close();
  right.close();
}

template <class S>
vtr::task<void> read_once(S& side) {
  (void)co_await side.read();
}

// A coroutine destroyed while it awaits a read.
template <class F>
vtr::task<void> abandoned_read(F& fixture, report&) {
  auto [left, right] = co_await fixture.connect();
  {
    vtr::task<void> reading = read_once(right);
    reading.handle().resume(); // suspends in the read: nothing was written
  } // destroys it
  left.close();
  right.close();
}

// A second read issued while one is outstanding.
template <class F>
vtr::task<void> second_read(F& fixture, report&) {
  auto [left, right] = co_await fixture.connect();
  auto first = right.read();
  auto second = right.read();
  left.close();
  right.close();
  (void)co_await first;
  (void)co_await second;
}

} // namespace vtr::io::testing::exchange_cases
