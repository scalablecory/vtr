// Contract suite for a UDP port that the cores of a program have together
// (net::on_core::bind_beside), whatever its sockets are made of:
//
//   for (const char* name : net::testing::shared_port_case_names)
//     CHECK(net::testing::run_shared_port_case(run, name).ok());
//
// `run(program, shared)` does as net::run_on_every_core, on two cores or more.
//
// The programs reach their own port at 127.0.0.1.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

namespace shared_port_cases {

inline constexpr io::ipv6_address here =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));
inline constexpr int senders = 64;

// What the cores of a case have seen together.
struct facts {
  const char* wrong = nullptr; // the first thing that did not hold
  std::array<unsigned, 4> came{};
  std::uint64_t cores = 0; // a bit for each that had a sender
};
using shared_facts = sync::guarded<facts>;

inline void check(shared_facts& of, bool holds, const char* what) {
  if (!holds)
    of.with([&](facts& it) { it.wrong = it.wrong != nullptr ? it.wrong : what; });
}
// Returns when all cores are at the step `at`, or have ended.
template <class Network>
vtr::task<void> together(Network& net, shared_facts& of, std::size_t at) {
  of.with([&](facts& it) { ++it.came[at]; });
  while (!net.core().stop().requested() &&
         of.with([&](facts& it) { return it.came[at]; }) < net.core().count())
    (void)co_await net.loop().sleep_for(time::milliseconds(1));
}

// Whether `call` throws a state_conflict with this code.
template <class Call>
bool conflicts(Call call, vtr::errc code) {
  try {
    call();
  } catch (const vtr::state_conflict& why) {
    return why.code() == code;
  }
  return false;
}

// Answers each datagram with the number of this core, whether it was cut, and its size. Every wait
// is stopped after `patience`, and begun again: none of them may lose a datagram.
template <class Network, class Socket>
vtr::task<void> answers(Network& net, Socket& socket, std::size_t room, time::duration patience) {
  std::array<std::byte, 64> in{}, out{};
  const io::cancel_token stop = net.core().stop();
  while (!stop.requested()) {
    const auto got = co_await io::within(net.loop(), patience, stop, [&](io::cancel_token enough) {
      return socket.receive_from(vtr::lease::borrow(std::span(in).first(room)), enough);
    });
    if (!got.status)
      continue;
    auto answer = vtr::lease::borrow(out);
    const auto bytes = answer.append(3);
    bytes[0] = static_cast<std::byte>(net.core().index());
    bytes[1] = static_cast<std::byte>(got.status->truncated ? 1 : 0);
    bytes[2] = static_cast<std::byte>(got.buffer.size());
    (void)co_await socket.send_to(std::move(answer), got.status->source);
  }
}

// What an answer of answers() says, and from which port it came.
struct said {
  bool came = false;
  std::uint8_t core = 0, cut = 0, size = 0;
  std::uint16_t from = 0;
};
// Sends `size` octets there, and waits for the answer.
template <class Network, class Socket>
vtr::task<said> ask(Network& net, Socket& socket, std::uint16_t port, std::uint32_t size) {
  std::array<std::byte, 64> out{}, in{};
  auto question = vtr::lease::borrow(out);
  question.commit(size);
  (void)co_await socket.send_to(std::move(question), {here, port});
  const auto got = co_await io::within(net.loop(), time::seconds(2), [&](io::cancel_token enough) {
    return socket.receive_from(vtr::lease::borrow(in), enough);
  });
  if (!got.status || got.buffer.size() != 3)
    co_return said{};
  const auto bytes = got.buffer.bytes();
  co_return said{.came = true,
                 .core = std::to_integer<std::uint8_t>(bytes[0]),
                 .cut = std::to_integer<std::uint8_t>(bytes[1]),
                 .size = std::to_integer<std::uint8_t>(bytes[2]),
                 .from = got.status->source.port()};
}

// Each sender stays with one core, and hears from the port that it sent to.
struct keeps_its_senders {
  static constexpr const char* name = "keeps_its_senders";
  vtr::task<void> operator()(auto& net, shared_facts& seen) const {
    auto listener = net.listen({here, 0});
    const std::uint16_t port = listener.local_endpoint().port();
    io::legacy_datagram_socket socket(net.bind_beside(listener));
    check(seen, socket.local_endpoint().port() == port, "the socket has the listener's port");
    co_await together(net, seen, 0);
    if (net.core().first())
      check(seen, net.loop().spawn(sends(net, seen, port)), "there is room for a task");
    co_await answers(net, socket, 64, time::milliseconds(2));
    co_await together(net, seen, 1);
  }
  template <class Network>
  static vtr::task<void> sends(Network& net, shared_facts& seen, std::uint16_t port) {
    for (int i = 0; i < senders; ++i) {
      io::legacy_datagram_socket one(net.bind({here, 0}));
      said first;
      for (std::uint32_t round = 0; round < 3; ++round) {
        const said now = co_await ask(net, one, port, round * 30); // an empty one too
        check(seen, now.came, "each datagram is answered");
        check(seen, now.from == port, "the answer comes from the port of all");
        check(seen, now.size == round * 30 && now.cut == 0, "a datagram arrives whole");
        check(seen, round == 0 || now.core == first.core, "a sender stays with one core");
        first = now;
      }
      seen.with([&](facts& it) { it.cores |= std::uint64_t{1} << first.core; });
    }
    const int had = std::popcount(seen.with([](facts& it) { return it.cores; }));
    check(seen, had >= 2, "the senders are divided between the cores");
    net.core().end_all();
  }
};

// What is longer than the receiver's room is cut there, and said to be.
struct cuts_what_is_long {
  static constexpr const char* name = "cuts_what_is_long";
  vtr::task<void> operator()(auto& net, shared_facts& seen) const {
    auto listener = net.listen({here, 0});
    io::legacy_datagram_socket socket(net.bind_beside(listener));
    co_await together(net, seen, 0);
    if (net.core().first())
      check(seen, net.loop().spawn(sends(net, seen, listener.local_endpoint().port())),
            "there is room for a task");
    co_await answers(net, socket, 10, time::seconds(10));
  }
  template <class Network>
  static vtr::task<void> sends(Network& net, shared_facts& seen, std::uint16_t port) {
    io::legacy_datagram_socket one(net.bind({here, 0}));
    const said cut = co_await ask(net, one, port, 11);
    check(seen, cut.came && cut.cut == 1 && cut.size == 10, "one octet too many is cut");
    const said fits = co_await ask(net, one, port, 10);
    check(seen, fits.came && fits.cut == 0 && fits.size == 10, "and none when it fits");
    net.core().end_all();
  }
};

// A close ends the receive that waits, as each later one, and the port is free after the last.
struct closes {
  static constexpr const char* name = "closes";
  vtr::task<void> operator()(auto& net, shared_facts& seen) const {
    auto listener = net.listen({here, 0});
    const std::uint16_t port = listener.local_endpoint().port();
    auto socket = net.bind_beside(listener);
    co_await vtr::when_all(waits(seen, socket), ends(net, socket));
    co_await together(net, seen, 0);
    if (net.core().first())
      check(seen, !conflicts([&] { (void)net.bind({here, port}); }, vtr::errc::address_in_use),
            "the port is free when all have closed");
    co_await together(net, seen, 1);
  }
  template <class Network, class Socket>
  static vtr::task<void> ends(Network& net, Socket& socket) {
    (void)co_await net.loop().sleep_for(time::milliseconds(20));
    socket.close();
  }
  template <class Socket>
  static vtr::task<void> waits(shared_facts& seen, Socket& socket) {
    std::array<std::byte, 64> in{};
    for (int i = 0; i < 2; ++i) {
      bool closed = false;
      try {
        (void)co_await socket.receive_from(vtr::lease::borrow(in));
      } catch (const vtr::state_conflict& why) {
        closed = why.code() == vtr::errc::closed;
      }
      check(seen, closed, "a receive at a closed socket throws closed");
    }
  }
};

// Another program's port is refused to all, and is there for all once that one has gone.
struct finds_it_taken {
  static constexpr const char* name = "finds_it_taken";
  vtr::task<void> operator()(auto& net, shared_facts& seen) const {
    auto listener = net.listen({here, 0});
    const io::ipv6_endpoint at = listener.local_endpoint();
    {
      using socket_type = decltype(net.bind(at));
      std::optional<socket_type> other;
      if (net.core().first())
        other.emplace(net.bind(at));
      co_await together(net, seen, 0);
      check(seen, conflicts([&] { (void)net.bind_beside(listener); }, vtr::errc::address_in_use),
            "a port that another program has is refused");
      co_await together(net, seen, 1);
    }
    co_await together(net, seen, 2);
    check(seen, !conflicts([&] { (void)net.bind_beside(listener); }, vtr::errc::address_in_use),
          "and is there when that one has gone");
    co_await together(net, seen, 3);
  }
};

} // namespace shared_port_cases

inline constexpr const char* shared_port_case_names[] = {
    shared_port_cases::keeps_its_senders::name, shared_port_cases::cuts_what_is_long::name,
    shared_port_cases::closes::name, shared_port_cases::finds_it_taken::name};

// Runs the case `name` of shared_port_case_names; the report says what did not hold.
template <class Run>
io::testing::report run_shared_port_case(const Run& run, std::string_view name) {
  io::testing::report result;
  result.expr = "no case of that name for a port of all cores";
  const auto tries = [&]<class Case>(Case program) {
    if (name != Case::name)
      return;
    result.suite_case = Case::name;
    shared_port_cases::shared_facts seen;
    try {
      run(program, seen);
      result.expr = seen.with([](shared_port_cases::facts& it) { return it; }).wrong;
    } catch (const vtr::failure&) {
      result.expr = "an operation threw a vtr::failure the case did not expect";
    }
  };
  tries(shared_port_cases::keeps_its_senders{});
  tries(shared_port_cases::cuts_what_is_long{});
  tries(shared_port_cases::closes{});
  tries(shared_port_cases::finds_it_taken{});
  return result;
}

} // namespace vtr::net::testing
