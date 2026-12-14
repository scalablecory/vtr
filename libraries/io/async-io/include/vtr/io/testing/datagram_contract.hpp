// Contract suite for datagram_socket implementations (uring UDP, native UDP, simulated).
//
// Fixture requirements:
//   typename F::socket_type;
//   vtr::task<std::pair<socket_type, socket_type>> open_pair(); // two bound sockets that can
//                                                               // reach each other
//   vtr::lease buffer();       // fresh, capacity >= 2048
//   bool run(vtr::task<void>);
// and, for a converted implementation (report.hpp's converted_fixture: its failures throw,
// as concepts.hpp's datagram_socket says):
//   static constexpr bool throws_failures = true;
//   std::size_t buffers_free();                   // leases buffer() can still hand out
//   socket_type bind_same(const socket_type& s);  // binds s's local endpoint again
// The cases a converted socket alone runs check bind's state_conflict (address_in_use) and
// the state_conflict (closed) of a closed socket's operations, with the lease back in its
// pool. That an ICMP-derived error stays a value is not checked: it needs a fixture that
// can make one, and none can.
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

// Binding an endpoint already bound throws state_conflict (address_in_use); the first
// socket still works.
template <class F>
vtr::task<void> bind_in_use(F& fixture, report& rep) {
  if constexpr (converted_fixture<F>) {
    auto [a, b] = co_await fixture.open_pair();
    VTR_CONTRACT_THROWS(rep, fixture.bind_same(a), vtr::state_conflict, error::address_in_use);
    auto out = fixture.buffer();
    out.append(1);
    auto sent = co_await b.send_to(std::move(out), a.local_endpoint());
    VTR_CONTRACT(rep, sent.status.has_value());
    auto got = co_await a.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, got.status && got.status->size == 1);
  }
  co_return;
}

template <class F, class D>
vtr::task<void> receive_expect_closed(F& fixture, D& socket, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await socket.receive_from(fixture.buffer()), vtr::state_conflict,
                      error::closed);
}
template <class D>
vtr::task<void> close_now(D& socket) {
  socket.close();
  co_return;
}

// A receive pending at close() throws state_conflict (closed), its lease back in the pool;
// a receive and a send started after it throw the same.
template <class F>
vtr::task<void> closed_socket_throws(F& fixture, report& rep) {
  if constexpr (converted_fixture<F>) {
    static_assert(noexcept(std::declval<typename F::socket_type&>().close()));
    auto [a, b] = co_await fixture.open_pair();
    const std::size_t free_before = fixture.buffers_free();
    co_await vtr::when_all(receive_expect_closed(fixture, b, rep), close_now(b));
    if (!rep.ok())
      co_return;
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
    co_await receive_expect_closed(fixture, b, rep);
    if (!rep.ok())
      co_return;
    auto out = fixture.buffer();
    out.append(1);
    VTR_CONTRACT_THROWS(rep, co_await b.send_to(std::move(out), a.local_endpoint()),
                        vtr::state_conflict, error::closed);
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  }
  co_return;
}

} // namespace datagram_cases

// The cases by name, for a test file that gives each its own test case
// (run_datagram_case) or runs them all in order (run_datagram_contract).
inline constexpr const char* datagram_case_names[] = {"roundtrip",   "boundaries",
                                                      "truncation",  "cancel_receive",
                                                      "bind_in_use", "closed_socket_throws"};

template <class F>
report run_datagram_case(F& f, std::string_view name) {
  using namespace datagram_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"roundtrip", &roundtrip<F>},     {"boundaries", &boundaries<F>},
      {"truncation", &truncation<F>},   {"cancel_receive", &cancel_receive<F>},
      {"bind_in_use", &bind_in_use<F>}, {"closed_socket_throws", &closed_socket_throws<F>},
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
