// Contract suite for byte_stream implementations (uring TCP, native TCP, simulated stream).
//
// Fixture requirements:
//   typename F::stream_type;
//   vtr::task<std::pair<stream_type, stream_type>> connect();  // two connected ends
//   vtr::lease buffer();                                     // fresh, capacity >= 2048
//   bool run(vtr::task<void>);  // drives the backend until the task finishes; false on stall
#pragma once

#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace stream_cases {

// The byte at offset `at` of the stream a case with `seed` writes; readers check it.
constexpr std::byte pattern_byte(std::uint32_t seed, std::size_t at) noexcept {
  return static_cast<std::byte>((seed + at) * 2654435761u >> 24);
}

template <class S>
vtr::task<void> read_exact(S& s, vtr::lease& l, std::size_t n, report& r) {
  while (l.size() < n) {
    auto c = co_await s.read(std::move(l));
    l = std::move(c.buffer);
    VTR_CONTRACT(r, c.status.has_value());
    VTR_CONTRACT(r, *c.status > 0);
  }
}

template <class F>
vtr::task<void> transfer(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  auto out = f.buffer();
  std::memcpy(out.append(5).data(), "hello", 5);
  auto w = co_await write_all(a, std::move(out));
  VTR_CONTRACT(r, w.status && *w.status == 5);
  VTR_CONTRACT(r, !w.buffer.empty()); // the lease comes back
  auto in = f.buffer();
  co_await read_exact(b, in, 5, r);
  if (!r.ok())
    co_return;
  VTR_CONTRACT(r, std::memcmp(in.bytes().data(), "hello", 5) == 0);
  // And the other direction.
  in.clear();
  std::memcpy(in.append(3).data(), "abc", 3);
  auto w2 = co_await write_all(b, std::move(in));
  VTR_CONTRACT(r, w2.status && *w2.status == 3);
  auto back = f.buffer();
  co_await read_exact(a, back, 3, r);
  if (!r.ok())
    co_return;
  VTR_CONTRACT(r, std::memcmp(back.bytes().data(), "abc", 3) == 0);
  a.close();
  b.close();
}

template <class F, class S>
vtr::task<void> bulk_writer(F& f, S& s, std::size_t total, std::uint32_t seed, report& r) {
  std::size_t sent = 0;
  while (sent < total) {
    auto l = f.buffer();
    std::size_t n = std::min<std::size_t>(l.tailroom(), total - sent);
    auto span = l.append(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i)
      span[i] = pattern_byte(seed, sent + i);
    auto c = co_await write_all(s, std::move(l));
    VTR_CONTRACT(r, c.status && *c.status == n);
    sent += n;
  }
}

template <class F, class S>
vtr::task<void> bulk_reader(F& f, S& s, std::size_t total, std::uint32_t seed, report& r) {
  std::size_t got = 0;
  while (got < total) {
    auto l = f.buffer();
    auto c = co_await s.read(std::move(l));
    VTR_CONTRACT(r, c.status.has_value());
    VTR_CONTRACT(r, *c.status > 0);
    auto b = c.buffer.bytes();
    VTR_CONTRACT(r, b.size() == *c.status);
    for (std::size_t i = 0; i < b.size(); ++i)
      VTR_CONTRACT(r, b[i] == pattern_byte(seed, got + i));
    got += b.size();
  }
}

template <class F>
vtr::task<void> bulk(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  constexpr std::size_t total = 256 * 1024;
  co_await vtr::when_all(bulk_writer(f, a, total, 7, r), bulk_reader(f, b, total, 7, r));
  a.close();
  b.close();
}

// Owned sends (io::send_owned: write_owned where the stream has it) interleaved with
// copied writes: the bytes arrive in write order, and an owned send gives the lease up.
template <class F, class S>
vtr::task<void> owned_writer(F& f, S& s, std::size_t total, std::uint32_t seed, report& r) {
  std::size_t sent = 0;
  for (unsigned i = 0; sent < total; ++i) {
    auto l = f.buffer();
    std::size_t n = std::min<std::size_t>(i % 2 ? 1000 : l.tailroom(), total - sent);
    auto span = l.append(static_cast<std::uint32_t>(n));
    for (std::size_t k = 0; k < n; ++k)
      span[k] = pattern_byte(seed, sent + k);
    if (i % 3 == 2) {
      auto c = co_await write_all(s, std::move(l));
      VTR_CONTRACT(r, c.status && *c.status == n);
    } else {
      auto c = co_await send_owned(s, std::move(l));
      VTR_CONTRACT(r, c.status && *c.status == n);
      VTR_CONTRACT(r, c.buffer.empty());
    }
    sent += n;
  }
}

template <class F>
vtr::task<void> owned_sends(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  constexpr std::size_t total = 192 * 1024;
  co_await vtr::when_all(owned_writer(f, a, total, 5, r), bulk_reader(f, b, total, 5, r));
  a.close();
  b.close();
}

// Gather writes (io::write_all_gather: write_gather where the stream has it, range by
// range otherwise): copied and borrowed ranges, empty ones among them, arrive in order,
// and the table comes back advanced to its end.
template <class F, class S>
vtr::task<void> gather_writer(F& f, S& s, std::size_t total, std::uint32_t seed, report& r) {
  auto backing = f.buffer(); // borrowed ranges point into it; it outlives each write
  auto store = backing.spare();
  std::size_t sent = 0;
  const auto pattern = [&](std::size_t at) { return pattern_byte(seed, at); };
  for (unsigned i = 0; sent < total; ++i) {
    auto g = f.buffer();
    VTR_CONTRACT(r, gather::begin(g));
    // Ranges: a short copy, an empty borrow, a long borrow, a copy (as chunk framing).
    const std::size_t sizes[] = {1 + i % 7, 0,
                                 std::min<std::size_t>(store.size(), 300 + i * 37 % 900), 2};
    for (unsigned k = 0; k < 4; ++k) {
      const std::size_t n = std::min(sizes[k], total - sent);
      if (k == 1 || k == 2) {
        for (std::size_t j = 0; j < n; ++j)
          store[j] = pattern(sent + j);
        VTR_CONTRACT(r, gather::add_borrowed(g, store.first(n)));
      } else {
        std::byte tmp[8];
        for (std::size_t j = 0; j < n; ++j)
          tmp[j] = pattern(sent + j);
        VTR_CONTRACT(r, gather::add_copy(g, std::span<const std::byte>(tmp, n)));
      }
      sent += n;
    }
    const std::size_t want = gather::remaining(g);
    auto c = co_await write_all_gather(s, std::move(g));
    VTR_CONTRACT(r, c.status && *c.status == want);
    VTR_CONTRACT(r, gather::remaining(c.buffer) == 0);
  }
}

template <class F>
vtr::task<void> gather_sends(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  // More than a send buffer holds, so some gathers are taken only in part.
  constexpr std::size_t total = 512 * 1024;
  co_await vtr::when_all(gather_writer(f, a, total, 11, r), bulk_reader(f, b, total, 11, r));
  a.close();
  b.close();
}

// Reads `total` bytes of the pattern, then EOF.
template <class F, class S>
vtr::task<void> bulk_reader_eof(F& f, S& s, std::size_t total, std::uint32_t seed, report& r) {
  co_await bulk_reader(f, s, total, seed, r);
  if (!r.ok())
    co_return;
  auto eof = co_await s.read(f.buffer());
  VTR_CONTRACT(r, eof.status.has_value() && *eof.status == 0);
}

// One gather with flush_and_shutdown_write whose borrowed range is larger than a send
// buffer, so it is taken in parts: every byte arrives, then EOF (the shutdown goes with
// the last part, not the first; M3 review M3N-6).
template <class F, class S>
vtr::task<void> big_gather_writer(S& s, std::size_t big, std::uint32_t seed, report& r,
                                  std::span<std::byte> store, vtr::lease g) {
  const auto pattern = [&](std::size_t at) { return pattern_byte(seed, at); };
  std::byte head[3], tail[2];
  for (std::size_t j = 0; j < 3; ++j)
    head[j] = pattern(j);
  for (std::size_t j = 0; j < big; ++j)
    store[j] = pattern(3 + j);
  for (std::size_t j = 0; j < 2; ++j)
    tail[j] = pattern(3 + big + j);
  VTR_CONTRACT(r, gather::begin(g));
  VTR_CONTRACT(r, gather::add_copy(g, head));
  VTR_CONTRACT(r, gather::add_borrowed(g, store.first(big)));
  VTR_CONTRACT(r, gather::add_copy(g, tail));
  auto c = co_await write_all_gather(s, std::move(g), {}, write_option::flush_and_shutdown_write);
  VTR_CONTRACT(r, c.status && *c.status == big + 5);
}

template <class F>
vtr::task<void> gather_shutdown(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  constexpr std::size_t big = 256 * 1024;
  static std::byte store[big]; // borrowed until the write completes
  co_await vtr::when_all(big_gather_writer<F>(a, big, 13, r, store, f.buffer()),
                         bulk_reader_eof(f, b, big + 5, 13, r));
  a.close();
  b.close();
}

// A gather with nothing to send still carries its option: the shutdown happens (M3 review
// M3N-4, as write_all does with an empty region).
template <class F>
vtr::task<void> gather_shutdown_empty(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  auto g = f.buffer();
  VTR_CONTRACT(r, gather::begin(g));
  VTR_CONTRACT(r, gather::add_copy(g, {}));
  auto w = co_await write_all_gather(a, std::move(g), {}, write_option::flush_and_shutdown_write);
  VTR_CONTRACT(r, w.status && *w.status == 0);
  auto eof = co_await b.read(f.buffer());
  VTR_CONTRACT(r, eof.status.has_value() && *eof.status == 0);
  a.close();
  b.close();
}

// The stream with only the byte_stream operations: no write_gather or write_owned, so
// io::write_all_gather takes its range-by-range path (M3 review M3N-7).
template <class S>
struct plain_stream {
  S* s;
  auto read(vtr::lease l, cancel_token t = {}) { return s->read(std::move(l), t); }
  auto write(vtr::lease l, cancel_token t = {}, write_option o = write_option::none) {
    return s->write(std::move(l), t, o);
  }
  result<void> shutdown_write() noexcept { return s->shutdown_write(); }
  void close() noexcept { s->close(); }
};

// gather_sends through the fallback.
template <class F>
vtr::task<void> gather_sends_plain(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  plain_stream<std::remove_reference_t<decltype(a)>> pa{&a};
  static_assert(byte_stream<decltype(pa)> && !gather_write_stream<decltype(pa)>);
  constexpr std::size_t total = 512 * 1024;
  co_await vtr::when_all(gather_writer(f, pa, total, 17, r), bulk_reader(f, b, total, 17, r));
  a.close();
  b.close();
}

// gather_shutdown through the fallback: the shutdown goes with the last range only.
template <class F>
vtr::task<void> gather_shutdown_plain(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  plain_stream<std::remove_reference_t<decltype(a)>> pa{&a};
  constexpr std::size_t big = 256 * 1024;
  static std::byte store[big];
  co_await vtr::when_all(big_gather_writer<F>(pa, big, 19, r, store, f.buffer()),
                         bulk_reader_eof(f, b, big + 5, 19, r));
  a.close();
  b.close();
}

template <class F>
vtr::task<void> full_duplex(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  constexpr std::size_t total = 128 * 1024;
  co_await vtr::when_all(bulk_writer(f, a, total, 1, r), bulk_reader(f, b, total, 1, r),
                         bulk_writer(f, b, total, 2, r), bulk_reader(f, a, total, 2, r));
  a.close();
  b.close();
}

template <class F>
vtr::task<void> eof_and_half_close(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  auto out = f.buffer();
  std::memcpy(out.append(4).data(), "last", 4);
  auto w = co_await write_all(a, std::move(out));
  VTR_CONTRACT(r, w.status.has_value());
  VTR_CONTRACT(r, a.shutdown_write().has_value());
  auto in = f.buffer();
  co_await read_exact(b, in, 4, r);
  if (!r.ok())
    co_return;
  auto c = co_await b.read(f.buffer());
  VTR_CONTRACT(r, c.status.has_value() && *c.status == 0); // EOF
  // Half-closed: b can still send to a.
  auto o2 = f.buffer();
  std::memcpy(o2.append(2).data(), "ok", 2);
  auto w2 = co_await write_all(b, std::move(o2));
  VTR_CONTRACT(r, w2.status.has_value());
  auto in2 = f.buffer();
  co_await read_exact(a, in2, 2, r);
  if (!r.ok())
    co_return;
  VTR_CONTRACT(r, std::memcmp(in2.bytes().data(), "ok", 2) == 0);
  a.close();
  b.close();
}

// Decision 0027: a flushed write arrives; flush_and_shutdown_write delivers its data, then
// EOF, and later writes fail with invalid_argument (copied and owned writes alike). The
// other direction stays open.
template <class F>
vtr::task<void> write_options(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  auto out = f.buffer();
  std::memcpy(out.append(5).data(), "flush", 5);
  auto w = co_await write_all(a, std::move(out), {}, write_option::flush);
  VTR_CONTRACT(r, w.status && *w.status == 5);
  auto in = f.buffer();
  co_await read_exact(b, in, 5, r);
  if (!r.ok())
    co_return;
  auto last = f.buffer();
  std::memcpy(last.append(4).data(), "last", 4);
  auto s = co_await write_all(a, std::move(last), {}, write_option::flush_and_shutdown_write);
  VTR_CONTRACT(r, s.status && *s.status == 4);
  auto in2 = f.buffer();
  co_await read_exact(b, in2, 4, r);
  if (!r.ok())
    co_return;
  VTR_CONTRACT(r, std::memcmp(in2.bytes().data(), "last", 4) == 0);
  auto eof = co_await b.read(f.buffer());
  VTR_CONTRACT(r, eof.status.has_value() && *eof.status == 0);
  auto more = f.buffer();
  more.append(1);
  auto refused = co_await a.write(std::move(more));
  VTR_CONTRACT(r, !refused.status && refused.status.error() == error::invalid_argument);
  VTR_CONTRACT(r, !refused.buffer.empty()); // the lease comes back
  if constexpr (owned_write_stream<typename F::stream_type>) {
    auto owned = f.buffer();
    owned.append(1);
    auto ro = co_await a.write_owned(std::move(owned));
    VTR_CONTRACT(r, !ro.status && ro.status.error() == error::invalid_argument);
  }
  // Half-closed: b still sends to a.
  auto back = f.buffer();
  std::memcpy(back.append(2).data(), "ok", 2);
  auto wb = co_await write_all(b, std::move(back));
  VTR_CONTRACT(r, wb.status.has_value());
  auto in3 = f.buffer();
  co_await read_exact(a, in3, 2, r);
  a.close();
  b.close();
}

// flush_and_shutdown_write with no data: the peer reads EOF.
template <class F>
vtr::task<void> shutdown_alone(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  auto w = co_await write_all(a, f.buffer(), {}, write_option::flush_and_shutdown_write);
  VTR_CONTRACT(r, w.status && *w.status == 0);
  auto eof = co_await b.read(f.buffer());
  VTR_CONTRACT(r, eof.status.has_value() && *eof.status == 0);
  a.close();
  b.close();
}

// An owned write with flush_and_shutdown_write: the lease is given up and EOF follows.
template <class F>
vtr::task<void> owned_shutdown(F& f, report& r) {
  if constexpr (owned_write_stream<typename F::stream_type>) {
    auto [a, b] = co_await f.connect();
    auto out = f.buffer();
    std::memcpy(out.append(3).data(), "end", 3);
    auto w = co_await a.write_owned(std::move(out), {}, write_option::flush_and_shutdown_write);
    VTR_CONTRACT(r, w.status && *w.status == 3);
    VTR_CONTRACT(r, w.buffer.empty());
    auto in = f.buffer();
    co_await read_exact(b, in, 3, r);
    if (!r.ok())
      co_return;
    auto eof = co_await b.read(f.buffer());
    VTR_CONTRACT(r, eof.status.has_value() && *eof.status == 0);
    a.close();
    b.close();
  }
}

template <class F, class S>
vtr::task<void> read_expect_canceled(F& f, S& s, cancel_token t, report& r) {
  auto c = co_await s.read(f.buffer(), t);
  VTR_CONTRACT(r, !c.status.has_value());
  VTR_CONTRACT(r, c.status.error() == error::canceled);
  VTR_CONTRACT(r, !c.buffer.empty()); // cancellation still returns the buffer
}

inline vtr::task<void> cancel_now(cancel_source& src) {
  src.request_cancel();
  co_return;
}

template <class F>
vtr::task<void> cancel_pending_read(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  cancel_source src;
  // The read suspends first; then the second child requests cancellation.
  co_await vtr::when_all(read_expect_canceled(f, b, src.token(), r), cancel_now(src));
  if (!r.ok())
    co_return;
  // The stream stays usable after a canceled read.
  auto out = f.buffer();
  std::memcpy(out.append(1).data(), "x", 1);
  auto w = co_await write_all(a, std::move(out));
  VTR_CONTRACT(r, w.status.has_value());
  auto in = f.buffer();
  co_await read_exact(b, in, 1, r);
  a.close();
  b.close();
}

template <class F>
vtr::task<void> precanceled(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  cancel_source src;
  src.request_cancel();
  co_await read_expect_canceled(f, b, src.token(), r);
  a.close();
  b.close();
}

template <class F>
vtr::task<void> peer_close_gives_eof(F& f, report& r) {
  auto [a, b] = co_await f.connect();
  a.close();
  auto c = co_await b.read(f.buffer());
  VTR_CONTRACT(r, (c.status.has_value() && *c.status == 0) ||
                      (!c.status && c.status.error() == error::connection_reset));
  b.close();
}

// abort() (io::abortable_stream): data the peer already read stays read, and the peer's
// next read fails with connection_reset, never end of stream; a read pending at the abort
// fails too. A no-op on a stream without abort().
template <class F, class S>
vtr::task<void> read_expect_reset(F& fixture, S& stream, report& rep) {
  auto c = co_await stream.read(fixture.buffer());
  VTR_CONTRACT(rep, !c.status.has_value()); // not end of stream, not data
  VTR_CONTRACT(rep, !c.status && c.status.error() == error::connection_reset);
}
template <class S>
vtr::task<void> abort_now(S& stream) {
  stream.abort();
  co_return;
}
template <class F>
vtr::task<void> abort_resets_peer(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    auto out = fixture.buffer();
    std::memcpy(out.append(4).data(), "data", 4);
    auto w = co_await write_all(a, std::move(out));
    VTR_CONTRACT(rep, w.status && *w.status == 4);
    auto in = fixture.buffer();
    co_await read_exact(b, in, 4, rep);
    if (!rep.ok())
      co_return;
    // b's read suspends first; then a aborts.
    co_await vtr::when_all(read_expect_reset(fixture, b, rep), abort_now(a));
    a.abort(); // a second abort, on a closed stream, does nothing
    b.close();
  }
}

// An abort the peer has not read up to yet: the peer may still read what was written
// before it (TCP need not deliver it), then its reads fail with connection_reset, never end
// of stream.
template <class F>
vtr::task<void> abort_before_read(F& fixture, report& rep) {
  if constexpr (abortable_stream<typename F::stream_type>) {
    auto [a, b] = co_await fixture.connect();
    auto out = fixture.buffer();
    std::memcpy(out.append(4).data(), "data", 4);
    auto w = co_await write_all(a, std::move(out));
    VTR_CONTRACT(rep, w.status && *w.status == 4);
    a.abort();
    std::size_t got = 0;
    for (;;) {
      auto c = co_await b.read(fixture.buffer());
      if (!c.status) {
        VTR_CONTRACT(rep, c.status.error() == error::connection_reset);
        break;
      }
      VTR_CONTRACT(rep, *c.status != 0); // never end of stream
      got += *c.status;
      VTR_CONTRACT(rep, got <= 4);
      if (*c.status == 0 || got > 4)
        break;
    }
    b.close();
  }
}

} // namespace stream_cases

// The cases by name, for a test file that gives each its own test case (run_stream_case)
// or runs them all in order (run_stream_contract).
inline constexpr const char* stream_case_names[] = {"transfer",           "bulk",
                                                    "full_duplex",        "owned_sends",
                                                    "eof_and_half_close", "cancel_pending_read",
                                                    "precanceled",        "peer_close_gives_eof",
                                                    "write_options",      "shutdown_alone",
                                                    "owned_shutdown",     "gather_sends",
                                                    "gather_shutdown",    "gather_shutdown_empty",
                                                    "gather_sends_plain", "gather_shutdown_plain",
                                                    "abort_resets_peer",  "abort_before_read"};

template <class F>
report run_stream_case(F& f, std::string_view name) {
  using namespace stream_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"transfer", &transfer<F>},
      {"bulk", &bulk<F>},
      {"full_duplex", &full_duplex<F>},
      {"owned_sends", &owned_sends<F>},
      {"eof_and_half_close", &eof_and_half_close<F>},
      {"cancel_pending_read", &cancel_pending_read<F>},
      {"precanceled", &precanceled<F>},
      {"peer_close_gives_eof", &peer_close_gives_eof<F>},
      {"write_options", &write_options<F>},
      {"shutdown_alone", &shutdown_alone<F>},
      {"owned_shutdown", &owned_shutdown<F>},
      {"gather_sends", &gather_sends<F>},
      {"gather_shutdown", &gather_shutdown<F>},
      {"gather_shutdown_empty", &gather_shutdown_empty<F>},
      {"gather_sends_plain", &gather_sends_plain<F>},
      {"gather_shutdown_plain", &gather_shutdown_plain<F>},
      {"abort_resets_peer", &abort_resets_peer<F>},
      {"abort_before_read", &abort_before_read<F>},
  };
  static_assert(std::size(cases) == std::size(stream_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no stream contract case of that name";
  return r;
}

template <class F>
report run_stream_contract(F& f) {
  for (const char* name : stream_case_names)
    if (report r = run_stream_case(f, name); !r.ok())
      return r;
  return {};
}

} // namespace vtr::io::testing
