// Contract suite for sources of fresh datagram sockets (`dns::socket_source`: the native
// stack's `net::udp_socket_source`, io_uring's `uring::udp_socket_source`). Each `open()`
// gives a socket on its own ephemeral port, and the ports are not predictable from one
// another (RFC 5452 10, RFC 6056: an observer who learns one query's port must not learn
// the next one's).
//
// Fixture requirements:
//   typename F::source_type;          // open() -> io::result<socket_type>, or for a
//                                     // converted source (report.hpp's converted_fixture:
//                                     // throws_failures) socket_type, a failure thrown
//   source_type& source();
//   peer_type& peer();                // a bound datagram socket the source's sockets reach
//   endpoint_type peer_endpoint();    // its address, as the source's sockets name it
//   vtr::lease buffer();              // fresh, capacity >= 2048
//   bool run(vtr::task<void>);
#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <string_view>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace socket_source_cases {

// One socket from the source, as an object with has_value() and `->` either way: a
// converted source's open() returns the socket (and throws a failure to bind), an
// unconverted one's an io::result.
template <class F>
auto open_one(F& fixture) {
  if constexpr (converted_fixture<F>) {
    using socket = typename F::source_type::socket_type;
    static_assert(std::same_as<decltype(fixture.source().open()), socket>);
    return std::optional<socket>(fixture.source().open());
  } else
    return fixture.source().open();
}

// `s` sends to the peer, which sees the datagram from `s`'s local port and answers it there.
template <class F, class S>
vtr::task<void> exchange(F& f, S& s, std::uint8_t tag, report& r) {
  auto out = f.buffer();
  out.append(1)[0] = std::byte{tag};
  auto sent = co_await s.send_to(std::move(out), f.peer_endpoint());
  VTR_CONTRACT(r, sent.status && *sent.status == 1);
  auto in = co_await f.peer().receive_from(f.buffer());
  VTR_CONTRACT(r, in.status && in.status->size == 1);
  VTR_CONTRACT(r, in.buffer.bytes()[0] == std::byte{tag});
  VTR_CONTRACT(r, in.status->source.port() == s.local_endpoint().port());
  auto reply = std::move(in.buffer);
  reply.clear();
  reply.append(1)[0] = std::byte{static_cast<std::uint8_t>(tag + 1)};
  auto back = co_await f.peer().send_to(std::move(reply), in.status->source);
  VTR_CONTRACT(r, back.status.has_value());
  auto got = co_await s.receive_from(f.buffer());
  VTR_CONTRACT(r, got.status && got.status->size == 1);
  VTR_CONTRACT(r, got.buffer.bytes()[0] == std::byte{static_cast<std::uint8_t>(tag + 1)});
}

// Two sockets open at once: each its own nonzero port, each reachable there.
template <class F>
vtr::task<void> fresh(F& f, report& r) {
  auto a = open_one(f);
  auto b = open_one(f);
  VTR_CONTRACT(r, a.has_value() && b.has_value());
  const auto pa = a->local_endpoint().port(), pb = b->local_endpoint().port();
  VTR_CONTRACT(r, pa != 0 && pb != 0 && pa != pb);
  co_await exchange(f, *a, 1, r);
  if (!r.ok())
    co_return;
  co_await exchange(f, *b, 3, r);
}

// Ports of sockets opened one after another (each closed before the next) follow no
// stride: a counter, even one started at a secret offset, gives the next port away.
template <class F>
vtr::task<void> unpredictable(F& f, report& r) {
  constexpr std::size_t n = 32;
  std::array<std::uint16_t, n> ports{};
  for (auto& p : ports) {
    auto s = open_one(f);
    VTR_CONTRACT(r, s.has_value());
    p = s->local_endpoint().port();
  }
  unsigned adjacent = 0, same_step = 0;
  for (std::size_t i = 1; i < n; ++i) {
    const int step = int{ports[i]} - int{ports[i - 1]};
    adjacent += step == 1 || step == -1;
    if (i > 1)
      same_step += step == int{ports[i - 1]} - int{ports[i - 2]};
  }
  // Uniform ports over thousands make either event rare (about 1 in 1000 per step).
  VTR_CONTRACT(r, adjacent <= 2);
  VTR_CONTRACT(r, same_step <= 2);
  co_return;
}

} // namespace socket_source_cases

inline constexpr const char* socket_source_case_names[] = {"fresh", "unpredictable"};

template <class F>
report run_socket_source_case(F& f, std::string_view name) {
  using namespace socket_source_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {{"fresh", &fresh<F>}, {"unpredictable", &unpredictable<F>}};
  static_assert(std::size(cases) == std::size(socket_source_case_names));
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
  r.expr = "no socket source contract case of that name";
  return r;
}

} // namespace vtr::io::testing
