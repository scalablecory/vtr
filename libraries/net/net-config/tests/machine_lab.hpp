// What net::machine's tests share: a machine on the office's cable, a server there that sends
// back what it hears, and how a connect to it by name ends.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::manner;
using machine_type = net::machine<net::testing::pluggable_card>;

struct office_machine {
  net::testing::office office;
  net::testing::office_board board{office};
  machine_type net;
  explicit office_machine(const net::machine_config& config = {}, std::uint64_t seed = 1)
      : office(seed), net(board, config) {}
};

inline constexpr std::uint16_t lab_port = 7001;
inline const io::ipv6_endpoint lab(io::ipv4_endpoint(net::testing::addr(77), lab_port));
inline const auto lab6_address = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, 0x77);

inline double seconds_of(time::duration span) { return static_cast<double>(span.ns) / 1e9; }
inline double since(machine_type& net, time::instant then) {
  return seconds_of(net.loop().now() - then);
}

// A lease of the first `size` bytes of `room`, as they are.
inline lease got_again(std::span<std::byte> room, std::size_t size) {
  lease made = lease::borrow(room);
  made.commit(size);
  return made;
}

// Answers each byte with the same one, until the guest goes, or is gone without a word.
inline task<void> echo_to(net::tcp6_stream guest, io::cancel_token stop) {
  std::array<std::byte, 64> room;
  try {
    while (true) {
      const auto got = co_await guest.read(lease::borrow(room), stop);
      if (!got.status || *got.status == 0)
        co_return;
      const auto sent =
          co_await guest.write(got_again(room, *got.status), stop, io::write_option::flush);
      if (!sent.status)
        co_return;
    }
  } catch (const failure&) {
  }
}
// Takes connections, as many at once as come.
inline task<void> echo(net::stack& at, exec::executor& loop, io::cancel_token stop) {
  auto door = at.tcp6_listen(lab_port);
  while (true) {
    auto guest = co_await door.accept(stop);
    if (!guest)
      co_return;
    loop.spawn(echo_to(std::move(*guest), stop));
  }
}

// An office with that server in it, called lab.example.
struct office_with_lab : office_machine {
  io::cancel_source close;
  net::stack* lab_machine = nullptr;
  explicit office_with_lab(const net::machine_config& config = {}, std::uint64_t seed = 1)
      : office_machine(config, seed) {
    office.name_server.hosts[1] = {.name = "lab.example", .address = net::testing::addr(77)};
    lab_machine = &office.add_machine(77);
    office.loop.spawn(echo(*lab_machine, office.loop, close.token()));
  }
  ~office_with_lab() { office.finish(close); }

  // A router that gives IPv6 addresses and is a name server, and the server has one too.
  void with_router() {
    office.router6 = net::testing::office::router::prefix;
    office.router_name_servers = 1;
    office.name_server.hosts[1].address6 = lab6_address;
    (void)lab_machine->add_ipv6_address(lab6_address);
  }
};

// One byte there and back.
inline task<bool> asks(net::machine_stream& lab_at, char what) {
  std::array<std::byte, 1> room{std::byte(what)};
  const auto sent = co_await lab_at.write(got_again(room, 1), {}, io::write_option::flush);
  if (!sent.status)
    co_return false;
  room[0] = {};
  const auto got = co_await lab_at.read(lease::borrow(room));
  co_return got.status && *got.status == 1 && room[0] == std::byte(what);
}

// How a connect to `name` ends, and when.
struct ending {
  std::optional<net::connect_error> error;
  double seconds = 0;
};
inline task<ending> try_name(machine_type& net, const char* name, std::uint16_t port = lab_port) {
  const time::instant before = net.loop().now();
  ending made;
  try {
    auto names = net.resolver();
    auto stream = co_await net::connect(net, names, name, port);
    CHECK(stream.valid());
  } catch (const failure& failed) {
    using enum net::connect_error;
    for (const net::connect_error each :
         {no_memory, no_such_name, local_name, names_silent, names_failed, nobody_answers, no_cable,
          no_address, no_name_server, not_running})
      if (failed.is(each))
        made.error = each;
    CHECK(made.error.has_value());
  }
  made.seconds = since(net, before);
  co_return made;
}
