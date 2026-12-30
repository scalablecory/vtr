// Contract suite for networks (vtr/net/network.hpp): what a program written over the concept
// may take for granted on each of them. The streams, listeners and sockets that a network
// gives have suites of their own (vtr/io/testing/), which their implementations run.
//
//   for (const char* name : net::testing::network_case_names)
//     CHECK(net::testing::run_network_case(fixture, name).ok());
//
// Fixture requirements:
//   net::network auto& network();     // the network under test
//   io::ipv6_address own_address();   // one at which the network reaches itself
//   std::uint16_t closed_port();      // a port there that nobody listens on, nor can meanwhile
//   bool run(vtr::task<void>);        // drives the network until the task has ended; false
//                                     // when it does not end
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

namespace network_cases {

// A lease of the caller's bytes that holds `text`.
inline vtr::lease holding(std::span<std::byte> room, std::string_view text) {
  auto out = vtr::lease::borrow(room);
  const auto bytes = std::as_bytes(std::span(text));
  std::ranges::copy(bytes, out.append(static_cast<std::uint32_t>(text.size())).begin());
  return out;
}
inline std::string_view text_of(const vtr::lease& got) {
  return {reinterpret_cast<const char*>(got.bytes().data()), got.size()};
}

// A listener on a free port, a connection to it, and bytes both ways.
template <class Fixture>
vtr::task<void> connects(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto listener = net.listen({fixture.own_address(), 0});
  const std::uint16_t port = listener.local_endpoint().port();
  VTR_CONTRACT(results, port != 0);
  auto here = co_await net.connect({fixture.own_address(), port}, {});
  VTR_CONTRACT(results, here.has_value());
  auto there = co_await listener.accept();
  VTR_CONTRACT(results, there.has_value());
  std::array<std::byte, 16> sent, room;
  auto out = co_await here->write(holding(sent, "hello"), {}, io::write_option::flush);
  VTR_CONTRACT(results, out.status && *out.status == 5);
  auto in = co_await there->read(vtr::lease::borrow(room));
  VTR_CONTRACT(results, in.status && text_of(in.buffer) == "hello");
  auto back = co_await there->write(holding(sent, "yes"), {}, io::write_option::flush);
  VTR_CONTRACT(results, back.status && *back.status == 3);
  auto got = co_await here->read(vtr::lease::borrow(room));
  VTR_CONTRACT(results, got.status && text_of(got.buffer) == "yes");
}

// Nobody listens: thrown, as connection_failure.
template <class Fixture>
vtr::task<void> refused(Fixture& fixture, io::testing::report& results) {
  const io::ipv6_endpoint nobody(fixture.own_address(), fixture.closed_port());
  VTR_CONTRACT_THROWS(results, co_await fixture.network().connect(nobody, {}),
                      vtr::connection_failure, vtr::errc::connection_refused);
}

// A connect that was stopped before it began is a value.
template <class Fixture>
vtr::task<void> stopped(Fixture& fixture, io::testing::report& results) {
  io::cancel_source stop;
  stop.request_cancel();
  const io::ipv6_endpoint nobody(fixture.own_address(), fixture.closed_port());
  auto made = co_await fixture.network().connect(nobody, stop.token());
  VTR_CONTRACT(results, !made.has_value());
  VTR_CONTRACT(results, made.error() == io::error::canceled);
}

template <class Stream>
vtr::task<io::result<std::size_t>> read_one(Stream& stream, io::cancel_token stop) {
  std::array<std::byte, 1> room;
  const auto got = co_await stream.read(vtr::lease::borrow(room), stop);
  co_return got.status;
}
inline vtr::task<void> request(io::cancel_source& stop) {
  stop.request_cancel();
  co_return;
}
// Starts to read one byte and stops it before the loop's next turn: how the read ended.
template <class Stream>
vtr::task<io::result<std::size_t>> glance(Stream& stream) {
  io::cancel_source stop;
  auto ended = co_await vtr::when_all(read_one(stream, stop.token()), request(stop));
  co_return std::get<0>(ended);
}

// What has arrived wins over a stop that comes later: bytes first, then the peer's end. Whoever
// kept a connection learns so whether it is still silent. Without anything there it is `canceled`,
// and what comes after that is not lost.
template <class Fixture>
vtr::task<void> arrived_wins(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto listener = net.listen({fixture.own_address(), 0});
  auto here = co_await net.connect(listener.local_endpoint(), {});
  VTR_CONTRACT(results, here.has_value());
  auto there = co_await listener.accept();
  VTR_CONTRACT(results, there.has_value());
  const auto nothing = co_await glance(*here);
  VTR_CONTRACT(results, !nothing && nothing.error() == io::error::canceled);
  std::array<std::byte, 4> sent;
  (void)co_await there->write(holding(sent, "ab"), {}, io::write_option::flush);
  there->close();
  (void)co_await net.loop().sleep_for(time::milliseconds(20)); // both have arrived
  for (const std::size_t expected : {1, 1, 0, 0}) {
    const auto seen = co_await glance(*here);
    VTR_CONTRACT(results, seen && *seen == expected);
  }
}

// Writes one byte and then stops the reader, before the loop's next turn where a write ends inside
// its call.
template <class Stream>
vtr::task<void> write_and_stop(Stream& stream, io::cancel_source& stop) {
  std::array<std::byte, 1> sent;
  (void)co_await stream.write(holding(sent, "z"), {}, io::write_option::flush);
  stop.request_cancel();
}

// A byte that arrives while its read is being stopped comes with that read or with the next one:
// which of the two is a matter of moments, so it is tried some times.
template <class Fixture>
vtr::task<void> late_stop(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto listener = net.listen({fixture.own_address(), 0});
  auto here = co_await net.connect(listener.local_endpoint(), {});
  VTR_CONTRACT(results, here.has_value());
  auto there = co_await listener.accept();
  VTR_CONTRACT(results, there.has_value());
  for (int round = 0; round < 30; ++round) {
    io::cancel_source stop, lost;
    auto ended =
        co_await vtr::when_all(read_one(*here, stop.token()), write_and_stop(*there, stop));
    io::result<std::size_t> got = std::get<0>(ended);
    if (!got) {
      VTR_CONTRACT(results, got.error() == io::error::canceled);
      const exec::executor::deadline limit(net.loop(), lost, net.loop().now() + time::seconds(5));
      got = co_await read_one(*here, lost.token());
    }
    VTR_CONTRACT(results, got && *got == 1);
  }
}

// A read whose stop came before it began takes nothing, not even what is there.
template <class Fixture>
vtr::task<void> stopped_before_read(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto listener = net.listen({fixture.own_address(), 0});
  auto here = co_await net.connect(listener.local_endpoint(), {});
  VTR_CONTRACT(results, here.has_value());
  auto there = co_await listener.accept();
  VTR_CONTRACT(results, there.has_value());
  io::cancel_source stop;
  co_await write_and_stop(*there, stop);
  (void)co_await net.loop().sleep_for(time::milliseconds(20)); // it has arrived
  const auto stopped = co_await read_one(*here, stop.token());
  VTR_CONTRACT(results, !stopped && stopped.error() == io::error::canceled);
  const auto next = co_await read_one(*here, {});
  VTR_CONTRACT(results, next && *next == 1);
}

// A port that is taken is thrown, for a listener and for a socket.
template <class Fixture>
vtr::task<void> port_taken(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto listener = net.listen({fixture.own_address(), 0});
  VTR_CONTRACT_THROWS(results, net.listen(listener.local_endpoint()), vtr::state_conflict,
                      vtr::errc::address_in_use);
  auto socket = net.bind({fixture.own_address(), 0});
  VTR_CONTRACT_THROWS(results, net.bind(socket.local_endpoint()), vtr::state_conflict,
                      vtr::errc::address_in_use);
  co_return;
}

// Two sockets, a datagram from one to the other, which knows where it came from.
template <class Fixture>
vtr::task<void> datagrams(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto one = net.bind({fixture.own_address(), 0});
  auto other = net.bind({fixture.own_address(), 0});
  std::array<std::byte, 16> sent, room;
  auto out = co_await one.send_to(holding(sent, "ping"), other.local_endpoint());
  VTR_CONTRACT(results, out.status && *out.status == 4);
  auto in = co_await other.receive_from(vtr::lease::borrow(room));
  VTR_CONTRACT(results, in.status && text_of(in.buffer) == "ping");
  VTR_CONTRACT(results, in.status->source == one.local_endpoint());
}

// A socket that asks to hold more than a new one does has all that come while its program is busy,
// in their order. One socket is all that a server over UDP has for its clients. The crowd is more
// than a new socket holds anywhere (Windows: 64 KiB, Linux: some 90 of this size), so a network
// that does nothing and says nothing fails. One whose system allows less says so; then the case
// shows only that the first come in order.
template <class Fixture>
vtr::task<void> holds_datagrams(Fixture& fixture, io::testing::report& results) {
  constexpr std::size_t crowd = 300, bytes = 1024;
  auto& net = fixture.network();
  auto one = net.bind({fixture.own_address(), 0});
  auto other = net.bind({fixture.own_address(), 0});
  std::array<char, 200> line;
  const std::size_t there = net.hold_datagrams(other, crowd * 2048, line).empty() ? crowd : 8;
  std::array<std::byte, bytes> sent{}, room;
  for (std::size_t i = 0; i < crowd; ++i) {
    sent[0] = static_cast<std::byte>(i / 256);
    sent[1] = static_cast<std::byte>(i % 256);
    auto from = vtr::lease::borrow(sent);
    from.commit(bytes);
    auto out = co_await one.send_to(std::move(from), other.local_endpoint());
    VTR_CONTRACT(results, out.status && *out.status == bytes);
    // On the way there is room for some, and for one while the way is not known yet.
    if (i % 8 == 0)
      (void)co_await net.loop().sleep_for(time::milliseconds(2));
  }
  (void)co_await net.loop().sleep_for(time::milliseconds(20)); // all have arrived
  for (std::size_t i = 0; i < there; ++i) {
    io::cancel_source lost;
    const exec::executor::deadline limit(net.loop(), lost, net.loop().now() + time::seconds(5));
    auto in = co_await other.receive_from(vtr::lease::borrow(room), lost.token());
    VTR_CONTRACT(results, in.status && in.status->size == bytes);
    VTR_CONTRACT(results,
                 static_cast<std::size_t>(room[0]) * 256 + static_cast<std::size_t>(room[1]) == i);
    VTR_CONTRACT(results, in.status->source == one.local_endpoint());
  }
}

// The network's resolver answers an address that is a text, of either family.
template <class Fixture>
vtr::task<void> finds_names(Fixture& fixture, io::testing::report& results) {
  auto names = fixture.network().resolver();
  const dns::result four = co_await names.resolve("192.0.2.1", dns::family::ipv4);
  VTR_CONTRACT(results, four.code == dns::status::ok && four.count == 1);
  VTR_CONTRACT(results, four.v4(0) == io::ipv4_address::from_octets(192, 0, 2, 1));
  const dns::result six = co_await names.resolve("2001:db8::1", dns::family::ipv6);
  VTR_CONTRACT(results, six.code == dns::status::ok && six.count == 1);
}

// Time passes on the loop, and the entropy gives other bytes each time.
template <class Fixture>
vtr::task<void> has_time_and_chance(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  const time::instant before = net.loop().now();
  const auto slept = co_await net.loop().sleep_for(time::milliseconds(2));
  VTR_CONTRACT(results, slept.has_value());
  VTR_CONTRACT(results, net.loop().now() - before >= time::milliseconds(2));
  std::array<std::byte, 16> one{}, other{};
  VTR_CONTRACT(results, net.entropy().fill(one) && net.entropy().fill(other));
  VTR_CONTRACT(results, one != other);
}

} // namespace network_cases

inline constexpr const char* network_case_names[] = {
    "connects",        "arrived_wins", "late_stop",          "stopped_before_read",
    "refused",         "stopped",      "port_taken",         "datagrams",
    "holds_datagrams", "finds_names",  "has_time_and_chance"};

// Runs the case `name` of network_case_names; the report says what did not hold.
template <class Fixture>
io::testing::report run_network_case(Fixture& fixture, std::string_view name) {
  static_assert(network<std::remove_cvref_t<decltype(fixture.network())>>);
  using namespace network_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(Fixture&, io::testing::report&);
  };
  const entry cases[] = {{"connects", &connects<Fixture>},
                         {"arrived_wins", &arrived_wins<Fixture>},
                         {"late_stop", &late_stop<Fixture>},
                         {"stopped_before_read", &stopped_before_read<Fixture>},
                         {"refused", &refused<Fixture>},
                         {"stopped", &stopped<Fixture>},
                         {"port_taken", &port_taken<Fixture>},
                         {"datagrams", &datagrams<Fixture>},
                         {"holds_datagrams", &holds_datagrams<Fixture>},
                         {"finds_names", &finds_names<Fixture>},
                         {"has_time_and_chance", &has_time_and_chance<Fixture>}};
  static_assert(std::size(cases) == std::size(network_case_names));
  io::testing::report results;
  for (const auto& each : cases) {
    if (name != each.name)
      continue;
    results.suite_case = each.name;
    const bool ended = fixture.run(io::testing::guarded<Fixture>(each.fn, fixture, results));
    if (!ended)
      results.expr = "did not complete (stall or timeout)";
    return results;
  }
  results.suite_case = "unknown case";
  results.expr = "no network contract case of that name";
  return results;
}

} // namespace vtr::net::testing
