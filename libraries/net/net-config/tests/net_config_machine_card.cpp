// net::machine on a card whose adapter is replaced by one with another hardware address, as a
// virtual machine's may be: what goes out, what ends, and what goes on.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vtr/exec/with_scope.hpp>
#include <vtr/neighbors/testing/names_contract.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/net_config/service_browser.hpp>

#include "machine_lab.hpp"

namespace {

constexpr io::mac_address first_mac{{0x02, 0, 0, 0, 0, 200}}, second_mac{{0x02, 0, 0, 0, 0, 201}};

// A cable at which there is one adapter after another. Its switch drops what does not come from
// the present one's address, and counts it.
class adapter_slot : public net::testing::pluggable_card {
public:
  static constexpr bool mac_may_change = true;
  adapter_slot(net::testing::pluggable_card cable, io::mac_address mac) noexcept
      : pluggable_card(cable), mac_(mac) {}

  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  void replace(io::mac_address mac) noexcept { mac_ = mac; }
  io::outcome<void> try_transmit(lease sent) {
    if (std::memcmp(sent.bytes().data() + 6, mac_.bytes.data(), 6) != 0) {
      ++strange_;
      return {};
    }
    return pluggable_card::try_transmit(std::move(sent));
  }
  [[nodiscard]] unsigned strange() const noexcept { return strange_; }

private:
  io::mac_address mac_;
  unsigned strange_ = 0;
};

struct slot_board : net::testing::office_board {
  using card_type = adapter_slot;
  io::mac_address first;
  slot_board(net::testing::office& at, io::mac_address mac) : office_board(at), first(mac) {}
  adapter_slot make_card(buffer_pool& frames) noexcept {
    return {office_board::make_card(frames), first};
  }
};
using slot_machine = net::machine<adapter_slot>;

// As office_with_lab, with that card.
struct office_with_slot {
  net::testing::office office;
  slot_board board;
  slot_machine net;
  io::cancel_source close;
  net::stack* lab_machine;
  explicit office_with_slot(std::uint64_t seed = 1, io::mac_address first = first_mac)
      : office(seed), board(office, first), net(board, {.hostname = "slot"}),
        lab_machine(&office.add_machine(77)) {
    office.loop.spawn(echo(*lab_machine, office.loop, close.token()));
  }
  ~office_with_slot() { office.finish(close); }
};

task<void> pause(slot_machine& net, time::duration span) {
  (void)co_await net.loop().sleep_for(span);
}
// The adapter goes, and another comes after `out`; at zero no look at the cable sees that.
task<void> exchange(slot_machine& net, io::mac_address next, time::duration out) {
  if (out != time::duration::zero()) {
    net.card().unplug();
    co_await pause(net, out);
  }
  net.card().replace(next);
  net.card().plug_in();
}
[[nodiscard]] bool is_at(const std::optional<io::ipv6_address>& at, std::uint8_t last) {
  return at == io::ipv6_address::mapped(net::testing::addr(last));
}

struct seen {
  std::optional<io::ipv6_address> before, after;
  bool answered = false, aborted = false, answered_again = false;
};
// An open connection, and a new one, across an exchange.
task<seen> across(office_with_slot& in, io::ipv6_endpoint to, io::mac_address next,
                  time::duration out) {
  seen all;
  auto open = co_await in.net.connect(to);
  all.answered = co_await asks(*open, 'a');
  all.before = in.net.own_address();
  in.office.dhcp.next = net::testing::addr(51); // for a client that the server does not know
  co_await exchange(in.net, next, out);
  try {
    const bool same = co_await asks(*open, 'b');
    CHECK(same);
  } catch (const failure& ended) {
    all.aborted = ended.is(errc::connection_aborted);
  }
  while (!in.net.has_cable()) // the machine has not looked yet
    co_await pause(in.net, 100_ms);
  auto again = co_await in.net.connect(to);
  all.answered_again = co_await asks(*again, 'c');
  all.after = in.net.own_address();
  co_return all;
}
} // namespace

TEST_CASE("machine: only a card that says so may have another hardware address") {
  CHECK(net::changing_card<adapter_slot>);
  CHECK(!net::changing_card<net::testing::pluggable_card>);
}

TEST_CASE("machine: with another hardware address it is a new client to the DHCP server, and "
          "nothing goes out from the old one") {
  for (const auto out : {0_s, 200_ms, 2_s, 9_s, 15_s})
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
      office_with_slot in(seed);
      const seen all = net::run(in.net, [&](auto&) { return across(in, lab, second_mac, out); });
      CHECK(all.answered);
      CHECK(all.aborted);
      CHECK(all.answered_again);
      CHECK(is_at(all.before, 50));
      CHECK(is_at(all.after, 51));
      CHECK(in.net.tcp_ip().mac() == second_mac);
      CHECK_EQ(in.net.card().strange(), 0u);
      CHECK_EQ(in.office.dhcp.discovers, 2u);
      CHECK(in.office.dhcp.client == second_mac);
    }
}

TEST_CASE("machine: an adapter that comes back with the same hardware address ends nothing") {
  for (const auto out : {200_ms, 2_s, 9_s}) {
    office_with_slot in;
    const seen all = net::run(in.net, [&](auto&) { return across(in, lab, first_mac, out); });
    CHECK(all.answered);
    CHECK(!all.aborted);
    CHECK(all.answered_again);
    CHECK(is_at(all.after, 50));
    CHECK_EQ(in.office.dhcp.discovers, 1u);
  }
}

namespace {
// A router that speaks every three seconds.
task<void> speak_often(net::testing::office& in, io::cancel_token stop) {
  while (!stop.requested()) {
    in.advertise_now();
    (void)co_await in.loop.sleep_for(3_s, stop);
  }
}
} // namespace

TEST_CASE("machine: with IPv6 alone it is reached at another hardware address too") {
  for (const auto out : {0_s, 2_s, 15_s}) {
    office_with_slot in;
    in.office.dhcp.now = manner::silent;
    in.office.router6 = net::testing::office::router::prefix;
    (void)in.lab_machine->add_ipv6_address(lab6_address);
    in.office.loop.spawn(speak_often(in.office, in.close.token()));
    const seen all = net::run(
        in.net, [&](auto&) { return across(in, {lab6_address, lab_port}, second_mac, out); });
    CHECK(all.answered);
    CHECK(all.aborted);
    CHECK(all.answered_again);
    CHECK_EQ(in.net.card().strange(), 0u);
  }
}

namespace {
task<bool> begins_without(slot_machine& net) {
  co_await pause(net, 5_s);
  CHECK(net.trouble() == net::connect_error::no_cable);
  net.card().replace(second_mac);
  net.card().plug_in();
  auto open = co_await net.connect(lab);
  const bool answered = co_await asks(*open, 'a');
  co_return answered;
}
} // namespace

TEST_CASE("machine: its first adapter may come after it was made") {
  office_with_slot in(1, {});
  in.net.card().unplug();
  CHECK(net::run(in.net, [](auto& on) { return begins_without(on); }));
  CHECK(in.net.tcp_ip().mac() == second_mac);
  CHECK_EQ(in.net.card().strange(), 0u);
}

TEST_CASE("machine: an adapter replaced between two runs is seen by the second") {
  office_with_slot in;
  net::run(in.net, [](auto& on) { return pause(on, 10_s); });
  in.net.card().replace(second_mac);
  net::run(in.net, [](auto& on) { return pause(on, 10_s); });
  CHECK(in.net.tcp_ip().mac() == second_mac);
  CHECK_EQ(in.net.card().strange(), 0u);
}

namespace {
task<bool> since_the_exchange(slot_machine& net) {
  co_await pause(net, 10_s);
  const time::instant then = net.loop().now();
  net.card().replace(second_mac);
  co_await pause(net, 10_s);
  co_return net.has_cable() && net.cable_since() >= then&& net.cable_since() < then + 1_s;
}
} // namespace

TEST_CASE("machine: another hardware address is a cable that has just been put in") {
  office_with_slot in;
  CHECK(net::run(in.net, [](auto& on) { return since_the_exchange(on); }));
}

namespace {
// The machine asks itself for a byte, before and after the exchange.
task<bool> asks_itself(office_with_slot& in, io::mac_address next) {
  auto open = co_await in.net.connect(lab);
  bool all = co_await asks(*open, 'a');
  for (int round = 0; round < 2; ++round) {
    const auto me = in.net.own_address();
    REQUIRE(me);
    auto self = co_await in.net.connect({*me, lab_port});
    const bool answered = co_await asks(*self, 'b');
    all = all && answered;
    if (round == 0) {
      co_await exchange(in.net, next, 2_s);
      co_await pause(in.net, 20_s);
    }
  }
  co_return all;
}
task<void> echo_at_home(office_with_slot& in, io::cancel_token stop) {
  auto door = in.net.listen({io::ipv6_address::any(), lab_port});
  while (true) {
    auto guest = co_await door.accept(stop);
    if (!guest)
      co_return;
    std::array<std::byte, 1> room;
    const auto got = co_await guest->read(lease::borrow(room), stop);
    if (got.status)
      (void)co_await guest->write(got_again(room, *got.status), stop, io::write_option::flush);
  }
}
task<void> ask_then_end(office_with_slot& in, io::mac_address next, exec::open_scope& beside,
                        bool& out_all) {
  out_all = co_await asks_itself(in, next);
  beside.cancel();
}
task<bool> at_home(office_with_slot& in, io::mac_address next) {
  bool all = false;
  co_await exec::with_scope([&](exec::open_scope& beside) {
    beside.start(echo_at_home(in, beside.token()));
    return ask_then_end(in, next, beside, all);
  });
  co_return all;
}
} // namespace

TEST_CASE("machine: it reaches itself also when its new address is the one that it used for "
          "itself") {
  // 02:00:00:00:00:c8 with the last byte's high bit changed (self_reach.hpp).
  constexpr io::mac_address same_as_its_neighbor{{0x02, 0, 0, 0, 0, 200 ^ 0x80}};
  office_with_slot in;
  CHECK(net::run(in.net, [&](auto&) { return at_home(in, same_as_its_neighbor); }));
}

namespace {
struct found {
  bool named = false, still_named = false, itself = false;
  std::optional<io::ipv4_address> before, after;
};
using name_type = decltype(net::machine_name(std::declval<slot_machine&>(),
                                             std::declval<const net::name_options&>()));

task<void> look_from(net::machine_name<>& laptop, std::optional<io::ipv4_address>& out_address) {
  const auto got = co_await laptop.find("slot.local", 3_s);
  if (got)
    out_address = got->v4();
}
// A laptop looks for the machine before and after an exchange.
task<void> look_across(office_with_slot& in, name_type& name, net::machine_name<>& laptop,
                       time::duration out, found& all, exec::open_scope& beside) {
  beside.start(name.run(beside.token()));
  const auto mine = co_await name.wait_for_name(30_s);
  all.named = mine && std::strcmp(*mine, "slot") == 0;
  co_await pause(in.net, 5_s);
  co_await look_from(laptop, all.before);
  in.office.dhcp.next = net::testing::addr(51);
  co_await exchange(in.net, second_mac, out);
  co_await pause(in.net, 20_s);
  co_await look_from(laptop, all.after);
  all.still_named = name.name() != nullptr && std::strcmp(name.name(), "slot") == 0;
  const auto self = co_await name.find("slot.local", 3_s);
  all.itself = self && *self == net::testing::addr(51);
  beside.cancel();
}
task<found> named_across(office_with_slot& in, name_type& name, net::machine_name<>& laptop,
                         time::duration out) {
  found all;
  co_await exec::with_scope(
      [&](exec::open_scope& beside) { return look_across(in, name, laptop, out, all, beside); });
  co_return all;
}
} // namespace

TEST_CASE("machine: its name goes on at the address of the next adapter") {
  for (const auto out : {0_s, 2_s, 15_s}) {
    office_with_slot in;
    net::stack& at = in.office.add_machine(60);
    net::machine_name<> laptop(at, in.office.loop, {.seed = {3, 4}, .hostname = "laptop"});
    in.office.loop.spawn(laptop.run(in.close.token()));
    name_type name(in.net, {.hostname = "slot"});
    const found all = net::run(in.net, [&](auto&) { return named_across(in, name, laptop, out); });
    CHECK(all.named);
    CHECK(all.before == net::testing::addr(50));
    CHECK(all.after == net::testing::addr(51));
    CHECK(all.still_named);
    CHECK(all.itself);
    in.office.finish(in.close); // before the laptop goes
  }
}

namespace {
using net::testing::name_cases::at_work;
struct looked {
  std::size_t before = 0, after = 0;
  std::string left;            // the name of the one that is there after it
  std::uint64_t questions = 0; // in the twenty seconds after the exchange
};
std::size_t count(net::service_browser& printers, std::string& out_last) {
  std::size_t number = 0;
  printers.each([&](const net::service& one) {
    ++number;
    out_last = one.name;
  });
  return number;
}
// One of two printers loses its power as the adapter is replaced.
task<looked> printers_across(office_with_slot& in, auto& from, net::testing::neighbor& goes,
                             time::duration out) {
  looked all;
  net::service_browser printers(from, "_ipp._tcp");
  at_work looking(in.net.loop(), printers);
  while (!in.net.own_address())
    co_await pause(in.net, 100_ms);
  co_await pause(in.net, 1000_s); // the next question is minutes away
  all.before = count(printers, all.left);
  const std::uint64_t asked = printers.stats().questions;
  goes.pull_plug();
  co_await exchange(in.net, second_mac, out);
  co_await pause(in.net, 20_s);
  all.after = count(printers, all.left);
  all.questions = printers.stats().questions - asked;
  co_await looking.end();
  co_return all;
}
// The same with a browser that is made of a name.
task<looked> named_printers_across(office_with_slot& in, net::testing::neighbor& goes,
                                   time::duration out) {
  net::machine_name name(in.net, {.hostname = "slot"});
  at_work named(in.net.loop(), name);
  const looked all = co_await printers_across(in, name, goes, out);
  co_await named.end();
  co_return all;
}
} // namespace

TEST_CASE("machine: after another adapter its browser asks anew, and what is silent then goes") {
  constexpr mdns::service laser{.instance = "Laser", .type = "_ipp._tcp", .port = 631};
  constexpr mdns::service inkjet{.instance = "Inkjet", .type = "_ipp._tcp", .port = 631};
  for (const bool named : {false, true})
    for (const auto out : {0_s, 2_s, 15_s}) {
      office_with_slot in;
      in.office.add_neighbor("printer", laser);
      net::testing::neighbor& goes = in.office.add_neighbor("other", inkjet);
      const looked all = net::run(in.net, [&](auto& on) {
        return named ? named_printers_across(in, goes, out) : printers_across(in, on, goes, out);
      });
      CHECK_EQ(all.before, 2u);
      CHECK_EQ(all.after, 1u);
      CHECK(all.left == "Laser");
      CHECK(all.questions >= 3u);
    }
}
