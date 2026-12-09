// Contract suite for datagram_socket implementations (uring UDP, native UDP, simulated).
//
// Fixture requirements:
//   typename F::socket_type;
//   vtr::task<std::pair<socket_type, socket_type>> open_pair(); // two bound sockets that can
//                                                               // reach each other
//   vtr::lease buffer();       // fresh, capacity >= 2048
//   bool run(vtr::task<void>);
#pragma once

#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace datagram_cases {

template <class F>
vtr::task<void> roundtrip(F& f, report& r) {
  auto [a, b] = co_await f.open_pair();
  auto out = f.buffer();
  std::memcpy(out.append(4).data(), "ping", 4);
  auto s = co_await a.send_to(std::move(out), b.local_endpoint());
  VTR_CONTRACT(r, s.status && *s.status == 4);
  VTR_CONTRACT(r, !s.buffer.empty());
  auto c = co_await b.receive_from(f.buffer());
  VTR_CONTRACT(r, c.status.has_value());
  VTR_CONTRACT(r, c.status->size == 4 && !c.status->truncated);
  VTR_CONTRACT(r, c.status->source.port() == a.local_endpoint().port());
  VTR_CONTRACT(r, std::memcmp(c.buffer.bytes().data(), "ping", 4) == 0);
  // Reply to the reported source.
  auto reply = std::move(c.buffer);
  reply.clear();
  std::memcpy(reply.append(4).data(), "pong", 4);
  auto s2 = co_await b.send_to(std::move(reply), c.status->source);
  VTR_CONTRACT(r, s2.status.has_value());
  auto c2 = co_await a.receive_from(f.buffer());
  VTR_CONTRACT(r, c2.status.has_value() && c2.status->size == 4);
  VTR_CONTRACT(r, std::memcmp(c2.buffer.bytes().data(), "pong", 4) == 0);
}

template <class F>
vtr::task<void> boundaries(F& f, report& r) {
  auto [a, b] = co_await f.open_pair();
  for (std::uint32_t n : {1u, 100u, 1000u}) {
    auto out = f.buffer();
    auto sp = out.append(n);
    for (std::uint32_t i = 0; i < n; ++i)
      sp[i] = static_cast<std::byte>(n + i);
    auto s = co_await a.send_to(std::move(out), b.local_endpoint());
    VTR_CONTRACT(r, s.status && *s.status == n);
  }
  for (std::uint32_t n : {1u, 100u, 1000u}) {
    auto c = co_await b.receive_from(f.buffer());
    VTR_CONTRACT(r, c.status && c.status->size == n);
    auto bytes = c.buffer.bytes();
    for (std::uint32_t i = 0; i < n; ++i)
      VTR_CONTRACT(r, bytes[i] == static_cast<std::byte>(n + i));
  }
}

template <class F>
vtr::task<void> truncation(F& f, report& r) {
  auto [a, b] = co_await f.open_pair();
  auto out = f.buffer();
  out.append(600);
  auto s = co_await a.send_to(std::move(out), b.local_endpoint());
  VTR_CONTRACT(r, s.status.has_value());
  auto small = f.buffer();
  small.clear(small.capacity() - 100); // only 100 bytes of spare space
  auto c = co_await b.receive_from(std::move(small));
  VTR_CONTRACT(r, c.status.has_value());
  VTR_CONTRACT(r, c.status->truncated);
  VTR_CONTRACT(r, c.buffer.size() == 100);
}

template <class F, class D>
vtr::task<void> expect_canceled(F& f, D& d, cancel_token t, report& r) {
  auto c = co_await d.receive_from(f.buffer(), t);
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled);
  VTR_CONTRACT(r, !c.buffer.empty());
}

inline vtr::task<void> cancel_now(cancel_source& src) {
  src.request_cancel();
  co_return;
}

template <class F>
vtr::task<void> cancel_receive(F& f, report& r) {
  auto [a, b] = co_await f.open_pair();
  cancel_source src;
  co_await vtr::when_all(expect_canceled(f, b, src.token(), r), cancel_now(src));
  if (!r.ok())
    co_return;
  cancel_source pre;
  pre.request_cancel();
  co_await expect_canceled(f, b, pre.token(), r);
}

} // namespace datagram_cases

// The cases by name, for a test file that gives each its own test case
// (run_datagram_case) or runs them all in order (run_datagram_contract).
inline constexpr const char* datagram_case_names[] = {"roundtrip", "boundaries", "truncation",
                                                      "cancel_receive"};

template <class F>
report run_datagram_case(F& f, std::string_view name) {
  using namespace datagram_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"roundtrip", &roundtrip<F>},
      {"boundaries", &boundaries<F>},
      {"truncation", &truncation<F>},
      {"cancel_receive", &cancel_receive<F>},
  };
  static_assert(std::size(cases) == std::size(datagram_case_names));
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
  r.expr = "no datagram contract case of that name";
  return r;
}

template <class F>
report run_datagram_contract(F& f) {
  for (const char* name : datagram_case_names)
    if (report r = run_datagram_case(f, name); !r.ok())
      return r;
  return {};
}

} // namespace vtr::io::testing
