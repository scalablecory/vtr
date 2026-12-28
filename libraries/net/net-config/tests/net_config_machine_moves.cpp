// net::machine that is carried from one network to another, starts before its cable is in, and
// leaves while others go on talking; what it says of a config that will not do.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>

#include "machine_lab.hpp"

namespace {

using router = net::testing::office::router;

task<void> pause(machine_type& net, time::duration span) {
  (void)co_await net.loop().sleep_for(span);
}
// Until the machine has an IPv6 address, and with `four` an IPv4 one.
task<void> has_addresses(machine_type& net, bool four) {
  while (net.ipv6().now().address.is_any() || (four && net.ipv4().now().address.is_any()))
    (void)co_await net.loop().sleep_for(100_ms);
}

// A machine on the cable that writes down what the net::machine sends.
struct listener {
  struct frame {
    time::instant at;
    bool six = false;
    io::ipv6_address source; // an IPv4 one mapped, ARP's included
    std::uint8_t icmp6 = 0;  // its type, or 0
  };
  sim::packet_port port;
  paged_buffer_pool<> buffers{2048};
  std::vector<frame> frames;
  explicit listener(office_with_lab& in)
      : port(in.office.network.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x67}}) {
    in.office.loop.spawn(run(in.office.loop, in.close.token()));
  }
  task<void> run(exec::executor& loop, io::cancel_token stop) {
    while (true) {
      auto got = co_await port.receive(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      const auto bytes = got.buffer.bytes();
      if (bytes.size() >= 42 && bytes[11] == std::byte{200}) // office_board's number
        frames.push_back(read(bytes, loop.now()));
    }
  }
  static frame read(std::span<const std::byte> bytes, time::instant now) {
    frame made{.at = now, .source = {}};
    const std::uint16_t type = load_be16(&bytes[12]);
    if (type == ethernet::type_ipv6 && bytes.size() > 54) {
      made.six = true;
      std::ranges::copy(bytes.subspan(22, 16), reinterpret_cast<std::byte*>(&made.source.bytes));
      if (bytes[20] == std::byte{ip::v6::next::icmp6})
        made.icmp6 = std::to_integer<std::uint8_t>(bytes[54]);
    } else {
      const std::size_t at = type == ethernet::type_ipv4 ? 26 : 28;
      made.source = io::ipv6_address::mapped(io::ipv4_address::from_octets(
          std::to_integer<std::uint8_t>(bytes[at]), std::to_integer<std::uint8_t>(bytes[at + 1]),
          std::to_integer<std::uint8_t>(bytes[at + 2]),
          std::to_integer<std::uint8_t>(bytes[at + 3])));
    }
    return made;
  }
  [[nodiscard]] std::ptrdiff_t count(auto which) const {
    return std::ranges::count_if(frames, which);
  }
};

struct moved_read {
  bool before = false;
  std::optional<errc> ended;
  double seconds = 0;
  std::optional<io::ipv6_address> address;
};
// An IPv6 connection reads while the machine is carried into a network where nobody answers.
task<moved_read> reads_elsewhere(office_with_lab& in, time::duration out, bool four) {
  machine_type& net = in.net;
  co_await has_addresses(net, four);
  auto open = co_await net.connect({lab6_address, lab_port});
  moved_read told;
  told.before = co_await asks(*open, 'a');
  net.card().unplug();
  co_await pause(net, out);
  (void)in.lab_machine->remove_ipv6_address(lab6_address);
  in.office.router6 = router::none;
  in.office.router_name_servers = 0;
  in.office.dhcp.now = manner::silent;
  net.card().plug_in();
  const time::instant back = net.loop().now();
  std::array<std::byte, 1> room;
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, back + 600_s);
  try {
    (void)co_await open->read(lease::borrow(room), late.token());
  } catch (const failure& failed) {
    told.ended = failed.code();
  }
  told.seconds = since(net, back);
  co_await pause(net, 1_s);
  told.address = net.own_address();
  co_return told;
}
} // namespace

TEST_CASE("machine: carried to another network, its IPv6 connections end and its address goes") {
  for (const bool four : {true, false})
    for (const auto out : {2000_ms, 9000_ms, 9900_ms, 10100_ms, 10200_ms, 10300_ms, 20000_ms}) {
      office_with_lab in;
      in.with_router();
      if (!four)
        in.office.dhcp.now = manner::silent;
      const moved_read told =
          net::run(in.net, [&](auto&) { return reads_elsewhere(in, out, four); });
      CHECK(told.before);
      CHECK(told.ended == errc::connection_aborted);
      CHECK(told.seconds < 11);
      CHECK(!told.address);
      if (told.seconds >= 11 || told.address)
        std::printf("four %d, out for %.1f s: %.1f s\n", four, seconds_of(out), told.seconds);
    }
}

namespace {
// Both DHCP servers fall silent while the cable is out for two seconds; with `router_stays` the
// router speaks when it is back. Whether the machine has an address 15 s later; with `four` it
// had an IPv4 one too.
task<bool> keeps_server_address(office_with_lab& in, bool router_stays, bool four) {
  co_await has_addresses(in.net, four);
  CHECK(in.net.ipv6().now().from_server);
  in.net.card().unplug();
  in.office.dhcp6.now = manner::silent;
  in.office.dhcp.now = manner::silent;
  if (!router_stays)
    in.office.router6 = router::none;
  co_await pause(in.net, 2_s);
  in.net.card().plug_in();
  co_await pause(in.net, 1_s);
  in.office.advertise_now();
  co_await pause(in.net, 14_s);
  co_return in.net.own_address().has_value();
}
} // namespace

TEST_CASE("machine: after a short pull, a DHCPv6 server's address goes where no router is") {
  for (const bool router_stays : {true, false}) {
    office_with_lab in;
    in.office.router6 = router::managed;
    in.office.dhcp.now = manner::silent;
    const bool has =
        net::run(in.net, [&](auto&) { return keeps_server_address(in, router_stays, false); });
    CHECK_EQ(has, router_stays);
  }
}

TEST_CASE("machine: a DHCPv6 server's address goes with the IPv4 one that nobody confirms") {
  for (const bool router_stays : {true, false}) {
    office_with_lab in;
    in.office.router6 = router::managed;
    CHECK(!net::run(in.net, [&](auto&) { return keeps_server_address(in, router_stays, true); }));
  }
}

namespace {
struct kept {
  bool before = false, after = false, much_later = false;
};
// The cable is pulled out for a moment and put into the same network.
task<kept> a_short_pull(office_with_lab& in, time::duration out, bool four) {
  machine_type& net = in.net;
  co_await has_addresses(net, four);
  auto open = co_await net.connect({lab6_address, lab_port});
  kept told;
  told.before = co_await asks(*open, 'a');
  net.card().unplug();
  co_await pause(net, out);
  net.card().plug_in();
  co_await pause(net, 2_s);
  in.office.advertise_now(); // the office's router speaks by itself, not when it is asked
  told.after = co_await asks(*open, 'b');
  co_await pause(net, 100_s);
  told.much_later = co_await asks(*open, 'c');
  co_return told;
}
} // namespace

TEST_CASE("machine: a short pull ends no IPv6 connection when the network is the same") {
  for (const bool four : {true, false})
    for (const auto out : {500_ms, 2000_ms, 9000_ms}) {
      office_with_lab in;
      in.with_router();
      if (!four)
        in.office.dhcp.now = manner::silent;
      const kept told = net::run(in.net, [&](auto&) { return a_short_pull(in, out, four); });
      CHECK(told.before);
      CHECK(told.after);
      CHECK(told.much_later);
    }
}

namespace {
// Datagrams all the time to an IPv4 and an IPv6 machine, whatever comes of them.
task<void> chatters(machine_type& net, const bool& over) {
  auto socket = net.bind({{}, 6000});
  std::array<std::byte, 1> room{std::byte{'!'}};
  while (!over) {
    // Several turns of the loop at one time: also the one between a look at the card and what
    // comes of it.
    for (int turn = 0; turn < 4; ++turn) {
      try {
        (void)co_await socket.send_to(got_again(room, 1), {lab.address(), 9});
        (void)co_await socket.send_to(got_again(room, 1), {lab6_address, 9});
      } catch (const failure&) {
      }
      co_await net.loop().yield();
    }
    (void)co_await net.loop().sleep_for(500_us);
  }
}
struct last_network {
  io::ipv6_address four, six;
  time::instant back;
};
task<last_network> chatters_elsewhere(office_with_lab& in, time::duration out, bool& over) {
  machine_type& net = in.net;
  co_await has_addresses(net, true);
  last_network told{.four = io::ipv6_address::mapped(net.ipv4().now().address),
                    .six = net.ipv6().now().address,
                    .back = {}};
  net.loop().spawn(chatters(net, over));
  co_await pause(net, 5030_ms); // between two looks at the card
  net.card().unplug();
  in.office.router6 = router::none;
  co_await pause(net, 1_s);
  in.office.dhcp.now = manner::silent;
  co_await pause(net, out - 1_s);
  told.back = net.loop().now();
  net.card().plug_in();
  co_await pause(net, 20_s);
  over = true;
  co_return told;
}
} // namespace

TEST_CASE("machine: after a long time without the cable, nothing goes out under an old address") {
  // The first ends before the machine has looked again: one look sees that the time is over and
  // that the cable is back.
  for (const auto out : {10010_ms, 10100_ms, 20000_ms}) {
    office_with_lab in;
    in.with_router();
    listener hears(in);
    bool over = false;
    const last_network last =
        net::run(in.net, [&](auto&) { return chatters_elsewhere(in, out, over); });
    const auto from_old = [&](const listener::frame& each) {
      return each.source == last.four || each.source == last.six;
    };
    CHECK(hears.count([&](const auto& each) { return each.at < last.back && from_old(each); }) >
          1000);
    CHECK_EQ(hears.count([&](const auto& each) { return each.at >= last.back && from_old(each); }),
             0);
    CHECK(hears.count([&](const auto& each) { return each.at >= last.back; }) > 0);
    in.office.finish(in.close); // before `hears` goes
  }
}

namespace {
task<double> plugged_in_after(office_with_lab& in, time::duration out) {
  machine_type& net = in.net;
  co_await pause(net, out);
  net.card().plug_in();
  const time::instant from = net.loop().now();
  co_await pause(net, 3_s); // for the address's check and the question
  in.office.advertise_now();
  while (!net.own_address() && since(net, from) < 300)
    co_await pause(net, 100_ms);
  co_return since(net, from);
}
} // namespace

TEST_CASE("machine: one that starts without a cable begins with IPv6 when it is in") {
  for (const auto out : {1_s, 3_s, 12_s}) {
    office_with_lab in;
    in.with_router();
    in.office.dhcp.now = manner::silent;
    listener hears(in);
    in.net.card().unplug();
    const double seconds = net::run(in.net, [&](auto&) { return plugged_in_after(in, out); });
    CHECK(seconds < 6);
    namespace type = ip::icmp6::type;
    // Whether somebody has its own address, before it asks for a router from there.
    const auto checks = [](const auto& each) {
      return each.six && each.icmp6 == type::neighbor_solicitation &&
             net::detail::is_unspecified(each.source);
    };
    const auto asks_router = [](const auto& each) {
      return each.icmp6 == type::router_solicitation;
    };
    const auto check = std::ranges::find_if(hears.frames, checks);
    const auto question = std::ranges::find_if(hears.frames, asks_router);
    REQUIRE(check != hears.frames.end());
    REQUIRE(question != hears.frames.end());
    CHECK(question->at - check->at >= 1_s);
    in.office.finish(in.close);
  }
}

namespace {
task<std::array<ending, 4>> refused_by_both(machine_type& net) {
  while (!net.own_address())
    co_await pause(net, 100_ms);
  std::array<ending, 4> all;
  all[0] = co_await try_name(net, "lab.example", 7002); // no listener there
  all[1] = co_await try_name(net, "lab.example");
  co_await pause(net, 20_s);
  all[2] = co_await try_name(net, "lab.example", 7002);
  all[3] = co_await try_name(net, "lab.example");
  co_return all;
}
} // namespace

TEST_CASE("machine: with one kind of address, a server that refuses is not the machine's fault") {
  for (const bool four : {true, false}) {
    office_with_lab in;
    in.with_router();
    if (four)
      in.office.router6 = router::none;
    else
      in.office.dhcp.now = manner::silent;
    const auto told = net::run(in.net, [](auto& on) { return refused_by_both(on); });
    CHECK(told[0].error == net::connect_error::nobody_answers);
    CHECK(told[0].seconds < (four ? 20 : 42)); // an address of the other kind may still come
    CHECK(!told[1].error);
    CHECK(told[2].error == net::connect_error::nobody_answers);
    CHECK(told[2].seconds < 1);
    CHECK(!told[3].error);
  }
}

namespace {
task<ending> tries_later(machine_type& net, time::duration wait) {
  co_await pause(net, wait);
  co_return co_await try_name(net, "lab.example");
}
} // namespace

TEST_CASE("machine: the first connect finds its way in each kind of network, at any moment") {
  for (const router kind : {router::none, router::managed, router::prefix, router::both})
    for (const std::uint8_t names : {std::uint8_t{0}, std::uint8_t{1}})
      for (const auto wait : {0_ms, 1000_ms, 2000_ms, 2500_ms, 3000_ms, 4000_ms, 10000_ms})
        for (std::uint64_t seed = 1; seed <= 3; ++seed) {
          office_with_lab in({}, seed);
          in.with_router();
          in.office.router6 = kind;
          in.office.router_name_servers = names;
          const ending told = net::run(in.net, [&](auto& on) { return tries_later(on, wait); });
          // The office's name server has two IPv6 addresses and answers from the one that is
          // nearer to the asker. With both kinds of router that is the other one than asked at,
          // so that these answers do not count, and the IPv4 server is asked after two tries.
          const double most = kind == router::both && names == 0 ? 10 : 9;
          CHECK(!told.error);
          CHECK(told.seconds < most);
          if (told.error || told.seconds >= most)
            std::printf("router %d with %d names, after %.1f s, seed %d: %.1f s\n",
                        static_cast<int>(kind), names, seconds_of(wait), static_cast<int>(seed),
                        told.seconds);
        }
}

namespace {
task<ending> with_names(machine_type& net, machine_type::resolver_type& names) {
  const time::instant before = net.loop().now();
  ending made;
  try {
    auto open = co_await net::connect(net, names, "lab.example", lab_port);
    const bool good = co_await asks(open, 'n');
    CHECK(good);
  } catch (const failure&) {
    made.error = net::connect_error::nobody_answers;
  }
  made.seconds = since(net, before);
  co_return made;
}
task<ending> names_elsewhere(office_with_lab& in, machine_type::resolver_type& names) {
  machine_type& net = in.net;
  const ending here = co_await with_names(net, names);
  CHECK(!here.error);
  net.card().unplug();
  co_await pause(net, 15_s);
  in.office.name_server.hosts[1].address = net::testing::addr(78); // the next network's
  in.lab_machine->configure({});
  net.card().plug_in();
  co_await pause(net, 1_s);
  co_return co_await with_names(net, names);
}
} // namespace

TEST_CASE("machine: a resolver that is kept forgets the names of the last network") {
  for (const bool while_it_runs : {true, false}) {
    office_with_lab in;
    net::stack& other = in.office.add_machine(78);
    in.office.loop.spawn(echo(other, in.office.loop, in.close.token()));
    auto names = in.net.resolver();
    ending there;
    if (while_it_runs) {
      there = net::run(in.net, [&](auto&) { return names_elsewhere(in, names); });
    } else { // carried there while it was not running
      CHECK(!net::run(in.net, [&](auto& on) { return with_names(on, names); }).error);
      in.office.name_server.hosts[1].address = net::testing::addr(78);
      in.lab_machine->configure({});
      there = net::run(in.net, [&](auto& on) { return with_names(on, names); });
    }
    CHECK(!there.error);
    CHECK(there.seconds < 10);
  }
}

namespace {
task<void> plugs_in(machine_type& net, time::duration after) {
  co_await pause(net, after);
  net.card().plug_in();
}
// Looks a name up just before the machine gives the network up, whose name server cannot hear.
task<ending> asks_while_out(machine_type& net, time::duration back_after) {
  CHECK(!(co_await try_name(net, "lab.example")).error);
  net.card().unplug();
  co_await pause(net, 9_s);
  if (back_after > 0_s)
    net.loop().spawn(plugs_in(net, back_after));
  co_return co_await try_name(net, "lab.example");
}
} // namespace

TEST_CASE("machine: a name asked for in the last network is asked for again in the next") {
  for (const auto back_after : {2_s, 3_s, 5_s}) {
    office_with_lab in;
    const ending made = net::run(in.net, [&](auto& on) { return asks_while_out(on, back_after); });
    CHECK(!made.error);
    CHECK(made.seconds < 20);
  }
  office_with_lab in; // and the cable stays out
  const ending none = net::run(in.net, [&](auto& on) { return asks_while_out(on, 0_s); });
  CHECK(none.error == net::connect_error::no_cable);
  CHECK(none.seconds < 12);
}

namespace {
task<void> advertises(office_with_lab& in, time::duration each, io::cancel_token stop) {
  while (!stop.requested()) {
    in.office.advertise_now();
    (void)co_await in.office.loop.sleep_for(each, stop);
  }
}
// Ends after `until`: with a connection open when `busy`, and with the cable out without `cable`.
task<time::instant> leaves_after(machine_type& net, time::duration until, bool busy, bool cable) {
  const time::instant end = net.loop().now() + until;
  std::optional<net::machine_stream> open;
  if (busy) {
    io::cancel_source late;
    const exec::executor::deadline limit(net.loop(), late, end);
    try {
      auto made = co_await net.connect(lab, late.token());
      if (made)
        open.emplace(std::move(*made));
    } catch (const failure&) {
    }
  }
  (void)co_await net.loop().sleep_until(end);
  if (!cable)
    net.card().unplug();
  co_return net.loop().now();
}
} // namespace

TEST_CASE("machine: it leaves within ten seconds, whatever others say meanwhile") {
  constexpr std::array manners{manner::honest, manner::silent, manner::refuses,
                               manner::stops_short};
  constexpr std::array routers{router::prefix, router::managed, router::both};
  constexpr std::array<std::uint32_t, 4> lifetimes{0, 300, 1800, 86'400 - 3600};
  double longest = 0;
  for (std::uint64_t seed = 1; seed <= 240; ++seed) {
    office_with_lab in({}, seed);
    in.with_router();
    in.office.router6 = routers[seed % routers.size()];
    in.office.name_server_seconds = lifetimes[seed / 3 % lifetimes.size()];
    in.office.dhcp.now = in.office.dhcp6.now = manners[seed / 2 % manners.size()];
    (void)in.office.add_neighbor("printer"); // speaks mDNS
    in.office.loop.spawn(advertises(in, seed % 2 != 0 ? 50_ms : 1000_ms, in.close.token()));
    // Each fourth part of a second from the start on, and long after it.
    const auto until = time::milliseconds(static_cast<std::int64_t>(seed % 40 * 250)) +
                       (seed % 5 == 0 ? 20_s : 0_s);
    const time::instant ended = net::run(
        in.net, [&](auto& on) { return leaves_after(on, until, seed % 4 != 0, seed % 7 != 0); });
    const double took = seconds_of(in.net.loop().now() - ended);
    if (took >= 10)
      std::printf("seed %d: %.1f s\n", static_cast<int>(seed), took);
    longest = std::max(longest, took);
    CHECK(in.net.has_left());
    CHECK_EQ(in.net.loop().armed_timers(), 0u);
    CHECK(in.board.told().empty());
  }
  CHECK(longest < 10);
}

namespace {
// Nobody waits for this one. It writes down how its connect ends.
task<void> works_later(machine_type& net, time::duration wait, std::optional<ending>& told) {
  (void)co_await net.loop().sleep_for(wait);
  told = co_await try_name(net, "lab.example");
}
task<time::instant> leaves_one_behind(machine_type& net, time::duration wait,
                                      std::optional<ending>& told) {
  start_detached(works_later(net, wait, told));
  if (wait > 60_s) // a second one that sleeps, for run() waits for no number of them
    start_detached(pause(net, wait));
  while (!net.own_address())
    co_await pause(net, 100_ms);
  co_return net.loop().now();
}
} // namespace

TEST_CASE("machine: a task that nobody waits for does not hold it, and is told that it has left") {
  for (const auto wait : {7_s, 3600_s}) {
    office_with_lab in;
    std::optional<ending> told;
    const time::instant ended =
        net::run(in.net, [&](auto& on) { return leaves_one_behind(on, wait, told); });
    CHECK(in.net.loop().now() - ended <= 10100_ms);
    CHECK_EQ(told.has_value(), wait == 7_s);
    if (!told) // it goes on when the machine runs again
      net::run(in.net, [&](auto& on) { return pause(on, 3600_s); });
    REQUIRE(told);
    CHECK(told->seconds < (wait == 7_s ? 0.1 : 10.0));
    CHECK(told->error ==
          (wait == 7_s ? std::optional(net::connect_error::not_running) : std::nullopt));
  }
}

TEST_CASE("machine: a config that will not do is refused with the name of its field") {
  using enum net::machine_config_error;
  constexpr std::size_t huge = std::numeric_limits<std::size_t>::max();
  struct refusal {
    net::machine_config config;
    net::machine_config_error error;
    std::string_view starts;
  };
  for (const refusal& each : {
           refusal{{.hostname = "fridge_3"}, hostname, "hostname has letters"},
           refusal{{.hostname = ""}, hostname, "hostname has letters"},
           refusal{{.patience = 0_s - 1_s}, patience, "patience is"},
           refusal{{.cable_patience = 0_s - 1_s}, cable_patience, "cable_patience is"},
           refusal{{.limits = {.connections = huge}}, connections, "limits.connections is"},
           refusal{{.limits = {.listeners = huge}}, listeners, "limits.listeners is"},
           refusal{{.limits = {.udp_sockets = 3}}, udp_sockets, "limits.udp_sockets is 4 to"},
           refusal{{.limits = {.udp_sockets = huge}}, udp_sockets, "limits.udp_sockets is 4 to"},
           refusal{{.limits = {.ipv6_addresses = 1}}, ipv6_addresses, "limits.ipv6_addresses is 2"},
           refusal{
               {.limits = {.ipv6_addresses = 17}}, ipv6_addresses, "limits.ipv6_addresses is 2"},
           refusal{{.limits = {.ipv6_groups = 65}}, ipv6_groups, "limits.ipv6_groups is 64"},
           refusal{{.limits = {.ipv6_routers = 256}}, ipv6_routers, "limits.ipv6_routers is 255"},
       }) {
    CHECK(!each.config.valid());
    net::testing::office office;
    net::testing::office_board board{office};
    bool thrown = false;
    try {
      const machine_type made(board, each.config);
    } catch (const invalid_argument& refused) {
      thrown = refused.is(each.error);
      CHECK(std::string_view(refused.what()).find(each.starts) != std::string_view::npos);
    }
    CHECK(thrown);
  }
}

TEST_CASE("machine: a config with one limit has the usual ones for the rest") {
  for (const net::machine_config& config :
       {net::machine_config{}, net::machine_config{.hostname = "fridge-3.kitchen"},
        net::machine_config{.limits = {.connections = 100}},
        net::machine_config{.limits = {.udp_sockets = 4}},
        net::machine_config{.limits = {.ipv6_addresses = 2}},
        net::machine_config{.limits = {.ipv6_addresses = 16, .ipv6_groups = 64}}}) {
    CHECK(config.valid());
    office_with_lab in(config);
    in.with_router();
    CHECK(!net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); }).error);
    const std::size_t asked = config.limits.connections;
    CHECK_EQ(in.net.tcp_ip().limits().connections,
             asked != 0 ? asked : net::stack_limits{}.connections);
  }
}
