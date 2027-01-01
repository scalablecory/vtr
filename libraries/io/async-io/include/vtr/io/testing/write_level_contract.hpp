// Contract suite of the write levels (concepts.hpp, above `byte_stream`; decision 0293) for
// byte_stream implementations: that `io::more` completes though nothing follows, that levels
// keep the order, that each level can end the output, that an end or a flush of no bytes redeems
// a promise, and that a canceled write leaves one standing.
//
// The fixture is stream_contract.hpp's. One that can see how much its device or kernel was
// given adds
//   std::uint64_t told(S& ours, S& peer)   grows whenever something that `ours` wrote gets
//                                          there
// and is asked two cases more: `flush_is_now` (when a flush's write suspends or returns, its
// bytes are there) and `more_is_held` (a short write with io::more isn't).
//
// What a stream does not do yet stands in the list that its test passes, each with the step of
// decision 0293 that brings it. Such a case runs all the same and has to fail in its deciding
// check: one that passes fails the test, so the list can't go stale.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <span>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

// A case of the suite that a stream fails until a step of decision 0293 is built.
struct later_case {
  std::string_view name;
  const char* step;
};

// A fixture that sees what its stream's device or kernel was given.
template <class F>
concept telling_fixture = requires(F& fixture, typename F::stream_type& stream) {
  { fixture.told(stream, stream) } -> std::convertible_to<std::uint64_t>;
};

namespace write_level_cases {

// What a case that a stream may fail for now reports in its deciding check.
inline constexpr const char flush_waits[] = "the flush left something for a later turn";
inline constexpr const char more_goes[] = "bytes written with io::more were not held";

template <class F>
vtr::lease text(F& fixture, std::string_view words) {
  auto filled = fixture.buffer();
  std::memcpy(filled.append(static_cast<std::uint32_t>(words.size())).data(), words.data(),
              words.size());
  return filled;
}

template <class F, class S>
vtr::task<void> says(F& fixture, S& from, std::string_view words, write_mode mode, report& out) {
  auto sent = co_await write_all(from, text(fixture, words), {}, mode);
  VTR_CONTRACT(out, sent.status && *sent.status == words.size());
}

// Reads until `words` came, and with `then_end` the end of the stream after them.
template <class F, class S>
vtr::task<void> hears(F& fixture, S& at, std::string_view words, bool then_end, report& out) {
  auto in = fixture.buffer();
  while (in.size() < words.size()) {
    auto got = co_await at.read(std::move(in));
    VTR_CONTRACT(out, got.status && *got.status != 0);
    in = std::move(got.buffer);
  }
  VTR_CONTRACT(out, in.size() == words.size() &&
                        std::memcmp(in.bytes().data(), words.data(), words.size()) == 0);
  if (then_end) {
    auto got = co_await at.read(fixture.buffer());
    VTR_CONTRACT(out, got.status && *got.status == 0);
  }
}

// io::more completes without what it promises: this task writes on only after that.
template <class F>
vtr::task<void> more_completes(F& fixture, report& out) {
  auto [ours, peer] = co_await fixture.connect();
  co_await says(fixture, ours, "he", more, out);
  if (out.ok())
    co_await says(fixture, ours, "llo", write, out);
  if (out.ok())
    co_await hears(fixture, peer, "hello", false, out);
}

// The bytes arrive in the order of the writes, whatever each one's level.
template <class F>
vtr::task<void> levels_keep_order(F& fixture, report& out) {
  auto [ours, peer] = co_await fixture.connect();
  static constexpr write_level levels[] = {more, write, more, flush, write, flush, more, more};
  static constexpr std::string_view letters = "abcdefgh";
  for (std::size_t i = 0; i < std::size(levels) && out.ok(); ++i)
    co_await says(fixture, ours, letters.substr(i, 1), levels[i], out);
  if (out.ok())
    co_await says(fixture, ours, ".", write, out);
  if (out.ok())
    co_await hears(fixture, peer, "abcdefgh.", false, out);
}

// io::end beside each level: the peer gets what was promised, these bytes and the end.
template <class F>
vtr::task<void> each_level_ends(F& fixture, report& out) {
  for (const write_level level : {more, write, flush}) {
    auto [ours, peer] = co_await fixture.connect();
    co_await says(fixture, ours, "good", more, out);
    if (out.ok())
      co_await says(fixture, ours, "bye", level | end, out);
    if (out.ok())
      co_await hears(fixture, peer, "goodbye", true, out);
    if (!out.ok())
      co_return;
    VTR_CONTRACT_THROWS(out, co_await ours.write(text(fixture, "?")), state_conflict,
                        error::closed);
  }
}

// shutdown_write() lets go of what was promised (io::end does in each_level_ends). close()
// needn't, so it has no case.
template <class F>
vtr::task<void> shutdown_redeems(F& fixture, report& out) {
  auto [ours, peer] = co_await fixture.connect();
  co_await says(fixture, ours, "last", more, out);
  if (!out.ok())
    co_return;
  ours.shutdown_write();
  co_await hears(fixture, peer, "last", true, out);
}

// A canceled write takes back its own bytes alone, or none when the stream took them first:
// what was promised before still comes.
template <class F>
vtr::task<void> cancel_keeps_promise(F& fixture, report& out) {
  auto [ours, peer] = co_await fixture.connect();
  co_await says(fixture, ours, "on", more, out);
  if (!out.ok())
    co_return;
  cancel_source stop;
  stop.request_cancel();
  auto gone = co_await ours.write(text(fixture, "x"), stop.token(), write);
  const bool taken = gone.status && *gone.status == 1;
  VTR_CONTRACT(out, taken || (!gone.status && gone.status.error() == error::canceled &&
                              gone.buffer.size() == 1));
  co_await says(fixture, ours, "ly", write, out);
  if (out.ok())
    co_await hears(fixture, peer, taken ? "onxly" : "only", false, out);
}

// A flush of no bytes (what TLS writes below its records, stream_writer::flush) completes with
// 0, lets go of what was promised, and is no end: with nothing promised it changes nothing. A
// lease without memory will do, also for a stream that takes buffers over.
template <class F>
vtr::task<void> empty_flush(F& fixture, report& out) {
  auto [ours, peer] = co_await fixture.connect();
  using stream = std::remove_cvref_t<decltype(ours)>;
  for (const bool owned : {false, true}) {
    if (owned && !owned_write_stream<stream>)
      break;
    co_await says(fixture, ours, "held", more, out);
    for (int i = 0; i < 2 && out.ok(); ++i) {
      if constexpr (owned_write_stream<stream>)
        if (owned) {
          auto sent = co_await ours.write_owned({}, {}, flush);
          VTR_CONTRACT(out, sent.status && *sent.status == 0);
          continue;
        }
      auto sent = co_await ours.write(i == 0 ? fixture.buffer() : vtr::lease{}, {}, flush);
      VTR_CONTRACT(out, sent.status && *sent.status == 0);
    }
    if (out.ok())
      co_await hears(fixture, peer, "held", false, out);
    if (out.ok())
      co_await says(fixture, ours, "next", write, out);
    if (out.ok())
      co_await hears(fixture, peer, "next", false, out);
    if (!out.ok())
      co_return;
  }
}

template <class F, class S>
vtr::task<void> look(F& fixture, S& ours, S& peer, std::uint64_t& out_told) {
  out_told = fixture.told(ours, peer);
  co_return;
}

// io::flush: when the write suspends or returns, the bytes are with the device or the kernel.
template <class F>
vtr::task<void> flush_is_now(F& fixture, report& out) {
  if constexpr (telling_fixture<F>) {
    auto [ours, peer] = co_await fixture.connect();
    const std::uint64_t before = fixture.told(ours, peer);
    std::uint64_t after = before;
    // The second runs when the first suspends, before any loop.
    co_await vtr::when_all(says(fixture, ours, "now", flush, out),
                           look(fixture, ours, peer, after));
    if (out.ok())
      co_await hears(fixture, peer, "now", false, out);
    if (out.ok() && after == before)
      out.expr = flush_waits;
  }
}

// io::more: a short write stays with the stream until it is redeemed.
template <class F>
vtr::task<void> more_is_held(F& fixture, report& out) {
  if constexpr (telling_fixture<F>) {
    auto [ours, peer] = co_await fixture.connect();
    const std::uint64_t before = fixture.told(ours, peer);
    co_await says(fixture, ours, "to", more, out);
    const bool held = fixture.told(ours, peer) == before;
    if (out.ok())
      co_await says(fixture, ours, "gether", write, out);
    if (out.ok())
      co_await hears(fixture, peer, "together", false, out);
    if (out.ok() && !held)
      out.expr = more_goes;
  }
}

} // namespace write_level_cases

// Runs every case. Those in `later` have to fail as their stream is known to.
template <class F>
report run_write_level_contract(F& fixture, std::span<const later_case> later = {}) {
  using namespace write_level_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"more_completes", &more_completes<F>},
      {"levels_keep_order", &levels_keep_order<F>},
      {"each_level_ends", &each_level_ends<F>},
      {"shutdown_redeems", &shutdown_redeems<F>},
      {"cancel_keeps_promise", &cancel_keeps_promise<F>},
      {"empty_flush", &empty_flush<F>},
      {"flush_is_now", &flush_is_now<F>},
      {"more_is_held", &more_is_held<F>},
  };
  std::size_t failed_as_told = 0;
  for (const auto& c : cases) {
    report r;
    r.suite_case = c.name;
    if (!fixture.run(guarded(c.fn, fixture, r)))
      r.expr = "did not complete (stall or timeout)";
    bool is_later = false;
    for (const later_case& known : later)
      is_later = is_later || known.name == c.name;
    if (is_later && r.ok()) {
      r.expr = "holds now: take it out of the list of later cases";
      return r;
    }
    if (is_later && (r.expr == flush_waits || r.expr == more_goes)) {
      ++failed_as_told;
      continue;
    }
    if (!r.ok())
      return r;
  }
  report r;
  if (failed_as_told != later.size()) {
    r.suite_case = "later";
    r.expr = "names a case that the suite does not have";
  }
  return r;
}

} // namespace vtr::io::testing
