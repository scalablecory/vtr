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

inline void fill(vtr::lease& l, std::size_t n, std::uint32_t seed) {
  auto s = l.append(static_cast<std::uint32_t>(n));
  for (std::size_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>((seed + i) * 2654435761u >> 24);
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
      span[i] = static_cast<std::byte>((seed + sent + i) * 2654435761u >> 24);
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
      VTR_CONTRACT(r, b[i] == static_cast<std::byte>((seed + got + i) * 2654435761u >> 24));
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
      span[k] = static_cast<std::byte>((seed + sent + k) * 2654435761u >> 24);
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

} // namespace stream_cases

// The cases by name, for a test file that gives each its own test case (run_stream_case)
// or runs them all in order (run_stream_contract).
inline constexpr const char* stream_case_names[] = {"transfer",           "bulk",
                                                    "full_duplex",        "owned_sends",
                                                    "eof_and_half_close", "cancel_pending_read",
                                                    "precanceled",        "peer_close_gives_eof"};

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
