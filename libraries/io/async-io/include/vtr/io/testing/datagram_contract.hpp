// Contract suite for datagram_socket implementations (uring UDP, native UDP, simulated).
//
// Fixture requirements:
//   typename F::socket_type;
//   vtr::task<std::pair<socket_type, socket_type>> open_pair(); // two bound sockets that can
//                                                               // reach each other
//   vtr::lease buffer();       // fresh, capacity >= 2048
//   bool run(vtr::task<void>);
//   std::size_t buffers_free();                   // leases buffer() can still hand out
//   socket_type bind_same(const socket_type& s);  // binds s's local endpoint again
// The socket's failures throw, as concepts.hpp's datagram_socket says (decision 0096): cases
// check bind's state_conflict (address_in_use) and the state_conflict (closed) of a closed
// socket's operations, with the lease back in its pool. A fixture that can make the network
// report an ICMP error also gives
//   vtr::task<std::pair<socket_type, socket_type>> refused_pair();
// two sockets as open_pair's, where the first sent a datagram to a port nobody is bound to
// and the network answered (or will answer) with a port unreachable (ICMP, or the
// simulator's model of it), and no datagram is on its way to either; `icmp_error_is_value`
// then checks the error is a value (connection_refused) on the first socket's next
// receive, once, and the socket goes on.
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/sends_together.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/waiting.hpp>
#include <vtr/io/whole_datagrams.hpp>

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
  auto [a, b] = co_await fixture.open_pair();
  VTR_CONTRACT_THROWS(rep, fixture.bind_same(a), vtr::state_conflict, error::address_in_use);
  auto out = fixture.buffer();
  out.append(1);
  auto sent = co_await b.send_to(std::move(out), a.local_endpoint());
  VTR_CONTRACT(rep, sent.status.has_value());
  auto got = co_await a.receive_from(fixture.buffer());
  VTR_CONTRACT(rep, got.status && got.status->size == 1);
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

template <class F, class D>
vtr::task<void> receive_refused(F& fixture, D& socket, report& rep) {
  using info = datagram_info<typename D::endpoint_type>;
  completion<info> got{std::unexpected(error::io_failure), {}};
  bool threw = false;
  try {
    got = co_await socket.receive_from(fixture.buffer());
  } catch (const vtr::failure&) {
    threw = true;
  }
  VTR_CONTRACT(rep, !threw);
  VTR_CONTRACT(rep, !got.status && got.status.error() == error::connection_refused);
  VTR_CONTRACT(rep, !got.buffer.empty());
}

// An ICMP port unreachable about an earlier datagram is a value (concepts.hpp: input an
// off-path sender can forge, item 4.3): the next receive completes with connection_refused
// and its lease, not a throw; reported once, so the next receive gets the next datagram;
// sends go on. Only for a fixture with refused_pair (the header comment).
template <class F>
vtr::task<void> icmp_error_is_value(F& fixture, report& rep) {
  if constexpr (requires { fixture.refused_pair(); }) {
    auto [a, b] = co_await fixture.refused_pair();
    co_await receive_refused(fixture, a, rep);
    if (!rep.ok())
      co_return;
    auto out = fixture.buffer();
    out.append(1)[0] = std::byte{7};
    auto sent = co_await b.send_to(std::move(out), a.local_endpoint());
    VTR_CONTRACT(rep, sent.status.has_value());
    auto got = co_await a.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, got.status && got.status->size == 1);
    VTR_CONTRACT(rep, got.buffer.bytes()[0] == std::byte{7});
    auto back = fixture.buffer();
    back.append(1)[0] = std::byte{8};
    auto again = co_await a.send_to(std::move(back), b.local_endpoint());
    VTR_CONTRACT(rep, again.status && *again.status == 1);
    auto echoed = co_await b.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, echoed.status && echoed.status->size == 1);
  }
  co_return;
}

// receive_waiting (waiting.hpp) hands out what has come, in its order and with its source, and
// no more; then receive_from goes on. Only for a socket that has it.
template <class F>
vtr::task<void> waiting_at_once(F& fixture, report& rep) {
  if constexpr (waiting_datagram_socket<typename F::socket_type>) {
    using endpoint_type = typename F::socket_type::endpoint_type;
    constexpr std::size_t count = 20, room = 100, places = 17;
    auto [a, b] = co_await fixture.open_pair();
    for (std::size_t i = 1; i <= count + 1; ++i) { // the last is longer than its room
      auto out = fixture.buffer();
      const std::uint32_t size = i <= count ? static_cast<std::uint32_t>(i) : room + 1;
      for (std::byte& octet : out.append(size))
        octet = static_cast<std::byte>(i);
      auto sent = co_await a.send_to(std::move(out), b.local_endpoint());
      VTR_CONTRACT(rep, sent.status.has_value());
    }
    auto word = fixture.buffer(); // what was sent before it has come when this has
    word.append(1);
    auto told = co_await b.send_to(std::move(word), a.local_endpoint());
    VTR_CONTRACT(rep, told.status.has_value());
    auto heard = co_await a.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, heard.status.has_value());

    std::array<std::array<std::byte, room>, places> rooms{};
    std::array<waiting_datagram<endpoint_type>, places> into{};
    for (std::size_t i = 0; i < places; ++i)
      into[i].room = rooms[i];
    std::size_t next = 1;
    for (const std::size_t expected : {places, count + 1 - places, std::size_t{0}}) {
      VTR_CONTRACT(rep, b.receive_waiting(into) == expected);
      for (std::size_t i = 0; i < expected; ++i, ++next) {
        const bool longer = next == count + 1;
        VTR_CONTRACT(rep, into[i].size == (longer ? room : next));
        VTR_CONTRACT(rep, into[i].truncated == longer);
        VTR_CONTRACT(rep, into[i].source == a.local_endpoint());
        VTR_CONTRACT(rep, into[i].room[into[i].size - 1] == static_cast<std::byte>(next));
      }
    }
    auto three = fixture.buffer();
    three.append(3);
    auto sent = co_await a.send_to(std::move(three), b.local_endpoint());
    VTR_CONTRACT(rep, sent.status.has_value());
    auto got = co_await b.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, got.status && got.status->size == 3);
    b.close();
    VTR_CONTRACT(rep, b.receive_waiting(into) == 0);
  }
  co_return;
}

template <class F>
vtr::task<void> send_sized(F& fixture, report& rep, typename F::socket_type& from,
                           const typename F::socket_type::endpoint_type& to, std::uint32_t size,
                           cancel_token stop) {
  auto out = fixture.buffer();
  for (std::byte& octet : out.append(size))
    octet = static_cast<std::byte>(size);
  const std::byte* const memory = out.bytes().data();
  auto sent = co_await from.send_to(std::move(out), to, stop);
  VTR_CONTRACT(rep, !sent.buffer.empty() && sent.buffer.bytes().data() == memory); // its own
  VTR_CONTRACT(rep, sent.status && *sent.status == size);
}

// A socket with sends_together has several on their way: each resumes its own waiter, with its own
// buffer, and every datagram arrives whole, in any order. A receive goes on beside them.
template <class F>
vtr::task<void> sends_together(F& fixture, report& rep) {
  if constexpr (together_datagram_socket<typename F::socket_type>) {
    auto [a, b] = co_await fixture.open_pair();
    const auto to = b.local_endpoint();
    cancel_source stop;
    for (int round = 0; round < 3; ++round) {
      co_await vtr::when_all(
          send_sized(fixture, rep, a, to, 1, {}), send_sized(fixture, rep, a, to, 2, stop.token()),
          send_sized(fixture, rep, a, to, 3, {}), send_sized(fixture, rep, a, to, 4, stop.token()),
          send_sized(fixture, rep, a, to, 5, {}), send_sized(fixture, rep, a, to, 6, {}));
      unsigned seen = 0;
      for (int i = 0; i < 6; ++i) {
        auto got = co_await b.receive_from(fixture.buffer());
        VTR_CONTRACT(rep, got.status && got.status->size >= 1 && got.status->size <= 6);
        for (const std::byte octet : got.buffer.bytes())
          VTR_CONTRACT(rep, octet == static_cast<std::byte>(got.status->size));
        seen |= 1U << got.status->size;
      }
      VTR_CONTRACT(rep, seen == 0b1111110);
    }
  }
  co_return;
}

// After never_fragment() a socket goes on as before, with datagrams that every link takes, in both
// directions. That a larger one is refused is for each implementation's own test, which has a
// link of a known size.
template <class F>
vtr::task<void> never_fragment(F& fixture, report& rep) {
  if constexpr (whole_datagram_socket<typename F::socket_type>) {
    auto [a, b] = co_await fixture.open_pair();
    VTR_CONTRACT(rep, a.never_fragment());
    VTR_CONTRACT(rep, a.never_fragment()); // once more changes nothing
    co_await send_sized(fixture, rep, a, b.local_endpoint(), 1200, {});
    auto there = co_await b.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, there.status && there.status->size == 1200 && !there.status->truncated);
    co_await send_sized(fixture, rep, b, a.local_endpoint(), 7, {});
    auto back = co_await a.receive_from(fixture.buffer());
    VTR_CONTRACT(rep, back.status && back.status->size == 7);
  }
  co_return;
}

} // namespace datagram_cases

// The cases by name, for a test file that gives each its own test case
// (run_datagram_case) or runs them all in order (run_datagram_contract).
inline constexpr const char* datagram_case_names[] = {
    "roundtrip",      "boundaries",           "truncation",          "cancel_receive",
    "bind_in_use",    "closed_socket_throws", "icmp_error_is_value", "waiting_at_once",
    "sends_together", "never_fragment"};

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
      {"bind_in_use", &bind_in_use<F>},
      {"closed_socket_throws", &closed_socket_throws<F>},
      {"icmp_error_is_value", &icmp_error_is_value<F>},
      {"waiting_at_once", &waiting_at_once<F>},
      {"sends_together", &sends_together<F>},
      {"never_fragment", &never_fragment<F>},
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
