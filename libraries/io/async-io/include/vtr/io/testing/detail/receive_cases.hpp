// The receive contract suite's cases (receive_contract.hpp, whose header comment states the
// fixture): one for each rule of receive_stream.hpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/receive_stream.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io::testing::receive_cases {

// The byte at `at` of what a writer sends.
constexpr std::byte sent_byte(std::size_t at) noexcept {
  return static_cast<std::byte>((at + 11) * 2654435761u >> 24);
}
inline bool is_sent(std::span<const std::byte> piece, std::size_t at) noexcept {
  for (const std::byte b : piece)
    if (b != sent_byte(at++))
      return false;
  return true;
}

// The fixture's drops_at_a_reset (receive_contract.hpp), false unless it says so.
template <class F>
inline constexpr bool drops_at_a_reset = [] {
  if constexpr (requires { F::drops_at_a_reset; })
    return F::drops_at_a_reset;
  return false;
}();

// Writes the bytes [from, to) of the pattern; `written` counts them as the stream takes them. It
// ends when the stream does.
template <class F, class S>
vtr::task<void> sends(F& fixture, S& stream, std::size_t from, std::size_t to,
                      std::size_t* written = nullptr) {
  while (from < to) {
    vtr::lease room = fixture.buffer();
    const std::size_t n = std::min<std::size_t>(room.tailroom(), to - from);
    for (std::byte& b : room.append(static_cast<std::uint32_t>(n)))
      b = sent_byte(from++);
    bool gone = false;
    try {
      const auto sent = co_await write_all(stream, std::move(room));
      gone = !sent.status;
    } catch (const vtr::failure&) {
      gone = true;
    }
    if (gone)
      co_return;
    if (written != nullptr)
      *written += n;
  }
}

// Looks at all that comes, checks it and consumes it, piece by piece, from byte `at` to `to`.
template <class S>
vtr::task<void> drains(S& stream, std::size_t at, std::size_t to, report& rep) {
  while (at < to) {
    const arrival said = co_await stream.wait();
    VTR_CONTRACT(rep, said == arrival::data);
    VTR_CONTRACT(rep, !stream.data().empty() && is_sent(stream.data(), at));
    at += stream.data().size();
    stream.consume(stream.data().size());
  }
  VTR_CONTRACT(rep, at == to);
}

// The three operations: what came lies in data(), what is consumed is gone, and the rest stays
// and ends the next wait at once.
template <class F>
vtr::task<void> looks_and_consumes(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  VTR_CONTRACT(rep, b.data().empty());
  b.consume(0);
  co_await sends(fixture, a, 0, 100);
  std::size_t at = 0;
  while (at < 100) {
    const arrival said = co_await b.wait();
    VTR_CONTRACT(rep, said == arrival::data);
    VTR_CONTRACT(rep, !b.data().empty() && is_sent(b.data(), at));
    const std::size_t seen = b.data().size();
    b.consume(1);
    ++at;
    if (seen > 1) {
      VTR_CONTRACT(rep, b.data().size() == seen - 1 && is_sent(b.data(), at));
      const arrival again = co_await b.wait();
      VTR_CONTRACT(rep, again == arrival::data);
      VTR_CONTRACT(rep, is_sent(b.data(), at));
    }
    at += b.data().size();
    b.consume(b.data().size());
  }
  VTR_CONTRACT(rep, b.data().empty());
  a.close();
  b.close();
}

// A parser of messages of many sizes, each of which waits for more than it has looked at: they
// are whole and right wherever the layer's buffers begin.
template <class F, class S>
vtr::task<void> parses(F& fixture, std::size_t total, S& stream, report& rep) {
  const std::size_t window = fixture.most_unread();
  const std::size_t largest = window == 0 ? 5000 : std::min<std::size_t>(5000, window / 2);
  std::size_t at = 0;
  for (std::size_t n = 1; at < total; n = (n * 7 + 3) % largest + 1) {
    const std::size_t size = std::min(n, total - at);
    while (stream.data().size() < size) {
      const std::size_t looked_at = stream.data().size();
      const arrival said = co_await stream.wait(looked_at);
      VTR_CONTRACT(rep, said == arrival::data);
      VTR_CONTRACT(rep, stream.data().size() > looked_at);
    }
    VTR_CONTRACT(rep, is_sent(stream.data().first(size), at));
    stream.consume(size);
    at += size;
    if (n % 5 == 0)
      co_await fixture.pause(vtr::time::microseconds(20)); // behind its sender, then ahead of it
  }
  VTR_CONTRACT(rep, at == total);
}
template <class F>
vtr::task<void> messages(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  constexpr std::size_t total = 300'000;
  co_await vtr::when_all(sends(fixture, a, 0, total), parses(fixture, total, b, rep));
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// One wait for more than comes at first: it ends when all of it is there, not with the first part.
template <class F, class S>
vtr::task<void> sends_in_parts(F& fixture, S& stream) {
  for (std::size_t at = 0; at < 1200; at += 400) {
    co_await fixture.pause(F::settles);
    co_await sends(fixture, stream, at, at + 400);
  }
}
template <class S>
vtr::task<void> waits_for_all(S& stream, std::size_t total, report& rep) {
  const arrival said = co_await stream.wait(total - 1);
  VTR_CONTRACT(rep, said == arrival::data);
  VTR_CONTRACT(rep, stream.data().size() == total && is_sent(stream.data(), 0));
}
template <class F>
vtr::task<void> less_ends_no_wait(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  co_await vtr::when_all(sends_in_parts(fixture, a), waits_for_all(b, 1200, rep));
  if (!rep.ok())
    co_return;
  b.consume(1200);
  a.close();
  b.close();
}

// wait(beyond) for what lies in many buffers: all of it lies together then, from the first
// unconsumed byte on.
template <class S>
vtr::task<void> gathers(S& stream, std::size_t count, std::size_t from, report& rep) {
  while (stream.data().size() < count) {
    const arrival said = co_await stream.wait(stream.data().size());
    VTR_CONTRACT(rep, said == arrival::data);
  }
  VTR_CONTRACT(rep, is_sent(stream.data(), from));
}
template <class F>
vtr::task<void> joins(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  const std::size_t most = fixture.most_unread();
  const std::size_t total = most == 0 ? 20'000 : std::min<std::size_t>(20'000, most / 2);
  co_await sends(fixture, a, 0, total);
  co_await fixture.pause(F::settles);
  for (std::size_t at = 0; at < total;) {
    const arrival said = co_await b.wait(total - at - 1);
    VTR_CONTRACT(rep, said == arrival::data);
    VTR_CONTRACT(rep, b.data().size() == total - at);
    VTR_CONTRACT(rep, is_sent(b.data(), at));
    const std::size_t used = std::min<std::size_t>(total - at, 3001);
    b.consume(used);
    at += used;
  }
  // And as they come: each wait for one more than there was.
  co_await vtr::when_all(sends(fixture, a, total, total + 500), gathers(b, 500, total, rep));
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// The piece stays where it is, unchanged, whatever comes behind it, until the reader's next
// call.
template <class F>
vtr::task<void> piece_stays(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  co_await sends(fixture, a, 0, 700);
  (void)co_await b.wait();
  const auto piece = b.data();
  const std::size_t most = fixture.most_unread();
  const std::size_t more = most == 0 ? 30'000 : most / 2;
  co_await sends(fixture, a, 700, more);
  co_await fixture.pause(F::settles);
  VTR_CONTRACT(rep, is_sent(piece, 0));
  VTR_CONTRACT(rep, b.data().data() == piece.data() && b.data().size() >= piece.size());
  co_await drains(b, 0, more, rep);
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// Only consume() opens the window: looking and waiting leave a fast sender where it stands. The
// first wait is not counted: over a system's socket it moves bytes out of the system's buffer.
template <class F, class S>
vtr::task<void> looks_long(F& fixture, S& stream, std::size_t total, const std::size_t& written,
                           report& rep) {
  co_await fixture.pause(F::settles);
  (void)co_await stream.wait();
  co_await fixture.pause(F::settles);
  const std::size_t before = written;
  for (std::size_t i = 0; i < 20; ++i) {
    const arrival said = co_await stream.wait(i);
    VTR_CONTRACT(rep, said == arrival::data);
    VTR_CONTRACT(rep, stream.data().size() <= fixture.most_unread());
    co_await fixture.pause(F::settles / 10);
  }
  VTR_CONTRACT(rep, written == before && written < total);
  co_await drains(stream, 0, total, rep);
}
template <class F>
vtr::task<void> only_consume_opens(F& fixture, report& rep) {
  const std::size_t most = fixture.most_unread();
  if (most == 0)
    co_return;
  auto [a, b] = co_await fixture.connect();
  std::size_t written = 0;
  const std::size_t total = most * 2 + 200'000;
  co_await vtr::when_all(sends(fixture, a, 0, total, &written),
                         looks_long(fixture, b, total, written, rep));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, written == total);
  a.close();
  b.close();
}

// `ended` comes after the last byte, and with what is left when that is not more than the reader
// has looked at. It is said again as often as it is asked.
template <class F>
vtr::task<void> ends(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  co_await sends(fixture, a, 0, 10);
  a.shutdown_write();
  const arrival all = co_await b.wait(10);
  VTR_CONTRACT(rep, all == arrival::ended);
  VTR_CONTRACT(rep, b.data().size() == 10 && is_sent(b.data(), 0));
  const arrival some = co_await b.wait();
  VTR_CONTRACT(rep, some == arrival::data);
  b.consume(4);
  const arrival rest = co_await b.wait(6);
  VTR_CONTRACT(rep, rest == arrival::ended);
  VTR_CONTRACT(rep, b.data().size() == 6 && is_sent(b.data(), 4));
  b.consume(6);
  for (int i = 0; i < 2; ++i) {
    const arrival none = co_await b.wait();
    VTR_CONTRACT(rep, none == arrival::ended);
  }
  VTR_CONTRACT(rep, b.data().empty());
  a.close();
  b.close();
}

// What is left at the end lies together, however many buffers it came in.
template <class F>
vtr::task<void> end_joins(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  const std::size_t most = fixture.most_unread();
  const std::size_t total = most == 0 ? 20'000 : std::min<std::size_t>(20'000, most / 2);
  co_await sends(fixture, a, 0, total);
  a.shutdown_write();
  co_await fixture.pause(F::settles);
  const arrival said = co_await b.wait(total);
  VTR_CONTRACT(rep, said == arrival::ended);
  VTR_CONTRACT(rep, b.data().size() == total && is_sent(b.data(), 0));
  b.consume(total);
  a.close();
  b.close();
}

// `full`: the sender has filled what there is, and that is no more than the reader has looked
// at. What is consumed makes room again.
template <class S>
vtr::task<void> looks_until_full(S& stream, std::size_t window, std::size_t total, report& rep) {
  const arrival never = co_await stream.wait(window); // before anything came
  VTR_CONTRACT(rep, never == arrival::full);
  std::size_t at = 0;
  for (; at < 2; ++at) { // also when some have been consumed
    arrival said = arrival::data;
    while (said == arrival::data) {
      const std::size_t looked_at = stream.data().size();
      said = co_await stream.wait(looked_at);
      VTR_CONTRACT(rep, said == arrival::data || said == arrival::full);
      VTR_CONTRACT(rep, said == arrival::full || stream.data().size() > looked_at);
    }
    VTR_CONTRACT(rep, stream.data().size() <= window && stream.data().size() > window / 2);
    VTR_CONTRACT(rep, is_sent(stream.data(), at));
    stream.consume(1);
  }
  co_await drains(stream, at, total, rep);
}
template <class F>
vtr::task<void> fills(F& fixture, report& rep) {
  const std::size_t most = fixture.most_unread();
  if (most == 0)
    co_return;
  auto [a, b] = co_await fixture.connect();
  const std::size_t total = most + 100'000;
  co_await vtr::when_all(sends(fixture, a, 0, total), looks_until_full(b, most, total, rep));
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// `full` joins nothing: the bytes lie as they lay, in the pieces in which they came.
template <class F>
vtr::task<void> full_joins_nothing(F& fixture, report& rep) {
  const std::size_t most = fixture.most_unread();
  if (most == 0)
    co_return;
  auto [a, b] = co_await fixture.connect();
  for (std::size_t at = 0; at < 300; at += 100) {
    co_await sends(fixture, a, at, at + 100);
    co_await fixture.pause(F::settles);
  }
  const arrival some = co_await b.wait();
  VTR_CONTRACT(rep, some == arrival::data);
  const auto piece = b.data();
  const arrival never = co_await b.wait(most);
  VTR_CONTRACT(rep, never == arrival::full);
  VTR_CONTRACT(rep, b.data().data() == piece.data() && b.data().size() == piece.size());
  const arrival all = co_await b.wait(299);
  VTR_CONTRACT(rep, all == arrival::data);
  VTR_CONTRACT(rep, b.data().size() == 300 && is_sent(b.data(), 0));
  b.consume(300);
  a.close();
  b.close();
}

// A canceled wait loses nothing: before anything comes, and at every moment around the arrival.
template <class S>
vtr::task<void> waits_once(S& stream, cancel_token stop, arrival& said) {
  said = co_await stream.wait(0, stop);
}
template <class F>
vtr::task<void> cancels(F& fixture, vtr::time::duration after, cancel_source& stop) {
  co_await fixture.pause(after);
  stop.request_cancel();
}
template <class F>
vtr::task<void> cancel_loses_nothing(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  arrival said = arrival::data;
  {
    cancel_source stop;
    co_await vtr::when_all(waits_once(b, stop.token(), said),
                           cancels(fixture, vtr::time::microseconds(100), stop));
    VTR_CONTRACT(rep, said == arrival::canceled);
    const arrival before = co_await b.wait(0, stop.token()); // asked for before it began
    VTR_CONTRACT(rep, before == arrival::canceled);
  }
  for (std::size_t step = 0; step < 50; ++step) {
    const std::size_t at = step * 10;
    cancel_source stop;
    co_await sends(fixture, a, at, at + 10);
    co_await vtr::when_all(
        waits_once(b, stop.token(), said),
        cancels(fixture, vtr::time::microseconds(static_cast<std::int64_t>(step) * 10), stop));
    VTR_CONTRACT(rep, said == arrival::canceled || said == arrival::data);
    if (said == arrival::data) { // what is there is told, whatever the token says
      VTR_CONTRACT(rep, !b.data().empty());
      const arrival again = co_await b.wait(0, stop.token());
      VTR_CONTRACT(rep, again == arrival::data);
    }
    co_await drains(b, at, at + 10, rep);
    if (!rep.ok())
      co_return;
  }
  a.close();
  b.close();
}

// A reset while a piece is held leaves it where it is. What came before is still data; then the
// wait throws, as often as it is asked.
template <class F>
vtr::task<void> reset_keeps_the_piece(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    co_await sends(fixture, a, 0, 600);
    (void)co_await b.wait(599);
    const auto piece = b.data();
    a.abort();
    co_await fixture.pause(F::settles);
    VTR_CONTRACT(rep, piece.size() == 600 && is_sent(piece, 0));
    const arrival first = co_await b.wait();
    VTR_CONTRACT(rep, first == arrival::data);
    b.consume(100);
    for (int i = 0; i < 2; ++i) {
      VTR_CONTRACT_THROWS(rep, co_await b.wait(500), vtr::connection_failure,
                          error::connection_reset);
      VTR_CONTRACT(rep, b.data().size() == 500 && is_sent(b.data(), 100));
    }
    b.consume(500);
    VTR_CONTRACT_THROWS(rep, co_await b.wait(), vtr::connection_failure, error::connection_reset);
    b.close();
  }
}
// The same for one who waits when it comes.
template <class S>
vtr::task<void> waits_for_reset(S& stream, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await stream.wait(), vtr::connection_failure,
                      error::connection_reset);
}
template <class F, class S>
vtr::task<void> aborts(F& fixture, S& stream) {
  co_await fixture.pause(F::settles);
  stream.abort();
}
template <class F>
vtr::task<void> reset_ends_a_wait(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    co_await vtr::when_all(waits_for_reset(b, rep), aborts(fixture, a));
    b.close();
  }
}

// A reset after the end takes nothing away: all had arrived. Who writes hears of it.
template <class F>
vtr::task<void> reset_after_the_end(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    co_await sends(fixture, a, 0, 600);
    a.shutdown_write();
    co_await fixture.pause(F::settles);
    if constexpr (drops_at_a_reset<F>)
      (void)co_await b.wait(600);
    a.abort();
    co_await fixture.pause(F::settles);
    const arrival first = co_await b.wait(599);
    VTR_CONTRACT(rep, first == arrival::data);
    for (int i = 0; i < 2; ++i) {
      const arrival said = co_await b.wait(600);
      VTR_CONTRACT(rep, said == arrival::ended);
      VTR_CONTRACT(rep, b.data().size() == 600 && is_sent(b.data(), 0));
    }
    b.consume(600);
    const arrival none = co_await b.wait();
    VTR_CONTRACT(rep, none == arrival::ended);
    if constexpr (drops_at_a_reset<F>) { // it may have sent none: the first write asks for it
      bool heard = false;
      for (int i = 0; i < 2 && !heard; ++i) {
        vtr::lease asks = fixture.buffer();
        (void)asks.append(10);
        try {
          (void)co_await write_all(b, std::move(asks));
        } catch (const vtr::connection_failure&) {
          heard = true;
        }
        co_await fixture.pause(F::settles);
      }
      VTR_CONTRACT(rep, heard);
    } else {
      vtr::lease answer = fixture.buffer();
      (void)answer.append(10);
      VTR_CONTRACT_THROWS(rep, co_await write_all(b, std::move(answer)), vtr::connection_failure,
                          error::connection_reset);
    }
    const arrival after = co_await b.wait();
    VTR_CONTRACT(rep, after == arrival::ended);
    b.close();
  }
}

// A reset that a write hears of first is no end: who reads gets what came before it, and then the
// failure, as often as it is asked.
template <class F>
vtr::task<void> reset_that_a_write_hears(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    co_await sends(fixture, a, 0, 100);
    co_await fixture.pause(F::settles);
    if constexpr (drops_at_a_reset<F>)
      (void)co_await b.wait(99);
    a.abort();
    co_await fixture.pause(F::settles);
    vtr::lease answer = fixture.buffer();
    (void)answer.append(10);
    VTR_CONTRACT_THROWS(rep, co_await write_all(b, std::move(answer)), vtr::connection_failure,
                        error::connection_reset);
    const arrival before = co_await b.wait(99);
    VTR_CONTRACT(rep, before == arrival::data);
    VTR_CONTRACT(rep, b.data().size() == 100 && is_sent(b.data(), 0));
    for (int i = 0; i < 2; ++i)
      VTR_CONTRACT_THROWS(rep, co_await b.wait(100), vtr::connection_failure,
                          error::connection_reset);
    b.consume(100);
    VTR_CONTRACT_THROWS(rep, co_await b.wait(), vtr::connection_failure, error::connection_reset);
    b.close();
  }
}

// Bytes that come one by one under one wait for many take memory as bytes do, not a buffer each.
template <class F, class S>
vtr::task<void> sends_bytes(F& fixture, S& stream, std::size_t total, std::size_t& most_held) {
  for (std::size_t at = 0; at < total; ++at) {
    co_await sends(fixture, stream, at, at + 1);
    co_await fixture.pause(F::settles / 1000);
    most_held = std::max(most_held, fixture.held());
  }
}
template <class F>
vtr::task<void> single_bytes_hold_little(F& fixture, report& rep) {
  constexpr std::size_t total = 1000;
  const std::size_t most = fixture.most_unread();
  if (most != 0 && most < 2 * total)
    co_return;
  auto [a, b] = co_await fixture.connect();
  std::size_t most_held = 0;
  co_await vtr::when_all(sends_bytes(fixture, a, total, most_held), waits_for_all(b, total, rep));
  VTR_CONTRACT(rep, most_held <= 16 * 1024);
  if (!rep.ok())
    co_return;
  b.consume(total);
  a.close();
  b.close();
}

// Peers that send a part of a message and are silent then stop nobody else, however few buffers
// the fixture lends: one with a whole message is heard. Over buffers without a limit it holds by
// itself; an implementation runs it with four at the most too.
inline constexpr std::size_t silent_peers = 4;
template <class S>
vtr::task<void> waits_for_ten(S& stream, bool& heard, report& rep) {
  const arrival said = co_await stream.wait(9);
  heard = true;
  VTR_CONTRACT(rep, said == arrival::data && is_sent(stream.data(), 0));
}
template <class F, class Pair>
vtr::task<void> sends_parts(F& fixture, Pair (&all)[silent_peers + 1], bool& heard, report& rep) {
  for (std::size_t i = 0; i < silent_peers; ++i)
    co_await sends(fixture, all[i].first, 0, 1);
  co_await fixture.pause(F::settles);
  co_await sends(fixture, all[silent_peers].first, 0, 10);
  for (int i = 0; i < 20 && !heard; ++i)
    co_await fixture.pause(F::settles);
  const bool beside_the_silent = heard;
  for (std::size_t i = 0; i < silent_peers; ++i)
    co_await sends(fixture, all[i].first, 1, 10);
  VTR_CONTRACT(rep, beside_the_silent);
}
template <class F>
vtr::task<void> parts_stop_nobody(F& fixture, report& rep) {
  std::pair<typename F::stream_type, typename F::stream_type> all[silent_peers + 1];
  for (auto& each : all)
    each = co_await fixture.connect();
  bool heard[silent_peers + 1] = {};
  co_await vtr::when_all(
      waits_for_ten(all[0].second, heard[0], rep), waits_for_ten(all[1].second, heard[1], rep),
      waits_for_ten(all[2].second, heard[2], rep), waits_for_ten(all[3].second, heard[3], rep),
      waits_for_ten(all[4].second, heard[4], rep),
      sends_parts(fixture, all, heard[silent_peers], rep));
  for (auto& each : all) {
    each.first.close();
    each.second.close();
  }
}

// A stream that is closed while somebody waits, and after it.
template <class S>
vtr::task<void> waits_for_close(S& stream, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await stream.wait(), vtr::state_conflict, error::closed);
}
template <class S>
vtr::task<void> closes(S& stream) {
  stream.close();
  co_return;
}
template <class F>
vtr::task<void> closed_throws(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  co_await vtr::when_all(waits_for_close(b, rep), closes(b));
  if (!rep.ok())
    co_return;
  co_await waits_for_close(b, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, b.data().empty());
  b.consume(0);
  a.close();
}

// The same when the wait was over already, and the reader had not run yet.
template <class S>
vtr::task<void> waits_past_its_end(S& stream, cancel_token stop, bool& closed, report& rep) {
  arrival said = arrival::data;
  bool threw = false;
  try {
    said = co_await stream.wait(0, stop);
  } catch (const vtr::state_conflict& failure) {
    threw = failure.is(error::closed);
  }
  VTR_CONTRACT(rep, closed ? threw : said == arrival::canceled); // not closed: it ran at once
}
template <class S>
vtr::task<void> cancels_and_closes(S& stream, cancel_source& stop, bool& closed) {
  stop.request_cancel();
  closed = true;
  stream.close();
  co_return;
}
template <class F>
vtr::task<void> closed_before_it_ran(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  cancel_source stop;
  bool closed = false;
  co_await vtr::when_all(waits_past_its_end(b, stop.token(), closed, rep),
                         cancels_and_closes(b, stop, closed));
  a.close();
}

// take() gives bytes away: what comes later doesn't touch them, and they outlive the stream.
template <class F>
vtr::task<void> takes(F& fixture, report& rep) {
  vtr::lease first, second;
  {
    auto [a, b] = co_await fixture.connect();
    co_await sends(fixture, a, 0, 900);
    (void)co_await b.wait(899);
    VTR_CONTRACT(rep, b.data().size() == 900);
    first = b.take(300);
    VTR_CONTRACT(rep, b.data().size() == 600 && is_sent(b.data(), 300));
    second = b.take(600);
    VTR_CONTRACT(rep, b.data().empty());
    co_await sends(fixture, a, 900, 3000);
    co_await drains(b, 900, 3000, rep);
    if (!rep.ok())
      co_return;
    a.close();
    b.close();
  }
  co_await fixture.pause(F::settles);
  VTR_CONTRACT(rep, first.size() == 300 && is_sent(first.bytes(), 0));
  VTR_CONTRACT(rep, second.size() == 600 && is_sent(second.bytes(), 300));
  // They are the layer's buffers, and no longer held than they are needed.
  VTR_CONTRACT(rep, fixture.held() != 0);
  first.reset();
  second.reset();
  VTR_CONTRACT(rep, fixture.held() == 0);
}

// take() opens the window as consume() does, while the lease is still held.
template <class S>
vtr::task<void> takes_all(S& stream, std::size_t total, report& rep) {
  vtr::lease last;
  for (std::size_t at = 0; at < total;) {
    const arrival said = co_await stream.wait();
    VTR_CONTRACT(rep, said == arrival::data);
    last = stream.take(stream.data().size());
    VTR_CONTRACT(rep, is_sent(last.bytes(), at));
    at += last.size();
  }
}
template <class F>
vtr::task<void> taking_opens(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  const std::size_t total = fixture.most_unread() * 2 + 50'000;
  co_await vtr::when_all(sends(fixture, a, 0, total), takes_all(b, total, rep));
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// Who waits holds no buffer, nor does a stream of which everything was consumed.
template <class F, class S>
vtr::task<void> sends_to_who_waits(F& fixture, S& stream, report& rep) {
  co_await fixture.pause(F::settles);
  VTR_CONTRACT(rep, fixture.held() == 0);
  co_await sends(fixture, stream, 0, 5000);
  co_await fixture.pause(F::settles);
  VTR_CONTRACT(rep, fixture.held() == 0);
}
template <class F>
vtr::task<void> who_waits_holds_nothing(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  co_await vtr::when_all(drains(b, 0, 5010, rep),
                         [](F& fix, auto& out, report& results) -> vtr::task<void> {
                           co_await sends_to_who_waits(fix, out, results);
                           co_await sends(fix, out, 5000, 5010);
                         }(fixture, a, rep));
  if (!rep.ok())
    co_return;
  a.close();
  b.close();
}

// For a test that expects a panic: consumes one byte more than is there.
template <class F>
vtr::task<void> consumes_too_much(F& fixture) {
  auto [a, b] = co_await fixture.connect();
  co_await sends(fixture, a, 0, 10);
  (void)co_await b.wait(9);
  b.consume(11);
}

} // namespace vtr::io::testing::receive_cases
