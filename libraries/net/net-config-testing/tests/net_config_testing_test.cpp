// net_config_testing_test: the office itself. What its servers do is shown by net_config_test,
// which has each of their manners as its cause.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::addr;
using net::testing::office;
using time::seconds;

namespace {
// The frames that a machine sends in a minute, with an address from the office's server.
std::uint64_t frames_in_a_minute(std::uint64_t seed) {
  office place;
  net::leased_address address(place.machine, place.loop, {.seed = {seed, 2}});
  io::cancel_source stop;
  place.loop.spawn(address.run(stop.token()));
  place.run_for(seconds(60));
  CHECK(!address.now().address.is_any());
  stop.request_cancel();
  CHECK(place.run_to_the_end());
  return place.card.stats().tx_frames;
}

// How many machines on the cable have `address`.
std::size_t machines_at(const office& place, io::ipv4_address address) {
  std::size_t count = 0;
  for (const auto* host : place.network.hosts)
    count += host->net.interface().address == address ? 1 : 0;
  return count;
}

// Why the office gives no machine of this number; nothing when it does.
std::optional<errc> refusal_of(office& place, std::uint8_t last) {
  try {
    place.add_machine(last);
  } catch (const failure& refused) {
    return refused.code();
  }
  return {};
}
} // namespace

TEST_CASE("net-config-testing: with the same seeds every run is the same") {
  const std::uint64_t first = frames_in_a_minute(1);
  CHECK(first > 0u);
  CHECK_EQ(frames_in_a_minute(1), first);
}

TEST_CASE("net-config-testing: run_to_the_end tells of a task that does not end") {
  office place;
  io::cancel_source stop;
  net::leased_address address(place.machine, place.loop, {.seed = {1, 2}});
  place.loop.spawn(address.run(stop.token()));
  CHECK(!place.run_to_the_end()); // nobody has asked it to end
  stop.request_cancel();
  CHECK(place.run_to_the_end());
}

TEST_CASE("net-config-testing: a neighbor is found while it is on, and comes back") {
  office place;
  place.give_addresses();
  auto& first = place.add_neighbor("grinder");
  auto& second = place.add_neighbor("kettle");
  place.run_for(seconds(3));
  CHECK(place.laptop_finds("grinder.local") == addr(10));
  CHECK(place.laptop_finds("kettle.local") == addr(11));
  first.switch_off();
  second.pull_plug();
  place.run_for(seconds(3));
  CHECK(!place.laptop_finds("grinder.local"));
  CHECK(!place.laptop_finds("kettle.local"));
  first.switch_on();
  place.run_for(seconds(3));
  CHECK(place.laptop_finds("grinder.local") == addr(10));
}

TEST_CASE("net-config-testing: after a neighbor that is refused, the next one has its address "
          "alone") {
  office place;
  place.give_addresses();
  bool refused = false;
  try {
    place.add_neighbor("no.name");
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
  CHECK_EQ(machines_at(place, addr(10)), 0u);
  CHECK_EQ(place.add_neighbor("kettle").address(), addr(10));
  CHECK_EQ(machines_at(place, addr(10)), 1u);
  place.run_for(seconds(3));
  CHECK(place.laptop_finds("kettle.local") == addr(10));
}

TEST_CASE("net-config-testing: laptop_finds throws what is wrong with a name, and works on") {
  office place;
  place.give_addresses();
  place.add_neighbor("grinder");
  place.run_for(seconds(3));
  bool refused = false;
  try {
    (void)place.laptop_finds("grinder");
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
  CHECK(place.laptop_finds("grinder.local") == addr(10));
}

TEST_CASE(
    "net-config-testing: a neighbor takes a number that nobody has, and the 31st is refused") {
  office place;
  place.network.add_host(11);
  CHECK_EQ(place.add_neighbor("n0").address(), addr(10));
  CHECK_EQ(place.add_neighbor("n1").address(), addr(12));
  for (std::size_t i = 2; i < 30; ++i)
    place.add_neighbor(("n" + std::to_string(i)).c_str());
  bool refused = false;
  try {
    place.add_neighbor("n30");
  } catch (const out_of_space& e) {
    refused = e.code() == errc::no_space;
  }
  CHECK(refused);
  CHECK_EQ(machines_at(place, addr(40)), 1u); // the thirtieth
  CHECK_EQ(machines_at(place, addr(41)), 0u);
}

TEST_CASE("net-config-testing: a machine of the test's own has a number that nobody has") {
  office place;
  CHECK_EQ(place.add_machine(100).interface().address, addr(100));
  place.add_neighbor("grinder");
  for (const int last : {1, 2, 9, 10, 100, 153})
    CHECK(refusal_of(place, static_cast<std::uint8_t>(last)) == errc::address_in_use);
  for (const int last : {0, 255})
    CHECK(refusal_of(place, static_cast<std::uint8_t>(last)) == errc::invalid_argument);
  CHECK(!refusal_of(place, 101));
}

TEST_CASE("net-config-testing: nothing passes through a cable that is unplugged, and everything "
          "again once it is back") {
  office place;
  place.give_addresses();
  net::machine_name names(place.machine, place.loop, {.seed = {1, 2}, .hostname = "coffee"});
  io::cancel_source stop;
  place.loop.spawn(names.run(stop.token()));
  auto& grinder = place.add_neighbor("grinder");
  place.run_for(seconds(5));
  CHECK(place.laptop_finds("coffee.local") == addr(2));
  for (int round = 0; round < 2; ++round) {
    place.unplug();
    place.unplug(); // the same as once
    const std::uint64_t sent = place.card.stats().tx_frames, heard = place.card.stats().rx_frames,
                        taken = place.machine.stats().rx_frames;
    grinder.switch_off(); // says so to everybody
    CHECK(!place.laptop_finds("coffee.local"));
    CHECK(place.card.stats().rx_frames > heard); // came as far as the plug
    CHECK_EQ(place.machine.stats().rx_frames, taken);
    CHECK_EQ(place.card.stats().tx_frames, sent);
    CHECK_EQ(place.machine.interface().address, addr(2));
    grinder.switch_on();
    place.plug_in();
    place.plug_in();
    CHECK(place.laptop_finds("coffee.local") == addr(2));
  }
  place.unplug();
  place.finish(stop); // also without a cable
}

TEST_CASE("net-config-testing: a machine without its cable speaks into the void") {
  office place;
  place.give_addresses();
  place.unplug();
  const std::uint64_t spoken = place.machine.stats().tx_frames, sent = place.card.stats().tx_frames;
  net::machine_name names(place.machine, place.loop, {.seed = {1, 2}, .hostname = "coffee"});
  io::cancel_source stop;
  place.loop.spawn(names.run(stop.token()));
  place.run_for(seconds(5));
  CHECK(place.machine.stats().tx_frames > spoken);
  CHECK_EQ(place.card.stats().tx_frames, sent);
  place.finish(stop);
}

TEST_CASE("net-config-testing: the first frame after a cable is back comes alone") {
  office place;
  fixed_buffer_pool<2048, 2> buffers;
  sim::packet_port sender(place.network.seg, {{0x02, 0, 0, 0, 0, 200}});
  sim::packet_port port(place.network.seg, {{0x02, 0, 0, 0, 0, 201}});
  net::testing::pluggable_card card(port);
  const auto send = [&](std::uint32_t size) {
    lease frame = buffers.try_acquire();
    std::ranges::fill(frame.append(size), std::byte{0xff});
    CHECK(sender.try_transmit(std::move(frame)).has_value());
    place.run_for(seconds(1));
  };
  struct listener {
    static task<void> run(net::testing::pluggable_card& card, lease buffer, std::size_t& size) {
      const auto got = co_await card.receive(std::move(buffer));
      size = got.buffer.size();
      CHECK(got.status == size);
    }
  };
  std::size_t heard = 0;
  card.unplug();
  place.loop.spawn(listener::run(card, buffers.try_acquire(), heard));
  send(300);
  CHECK_EQ(heard, 0u);
  card.plug_in();
  send(200);
  CHECK_EQ(heard, 200u);
}

TEST_CASE("net-config-testing: an object that takes the card for itself is unplugged with it") {
  office place;
  net::any_address address(place.machine, place.card, place.loop, {.seed = {1, 2}});
  io::cancel_source stop;
  place.loop.spawn(address.run(stop.token()));
  place.run_for(seconds(30));
  CHECK(address.now().from_server);
  place.unplug();
  const std::uint64_t sent = place.card.stats().tx_frames;
  place.run_for(seconds(7200)); // twice as long as the lease
  CHECK(!address.now().from_server);
  CHECK_EQ(place.card.stats().tx_frames, sent);
  place.finish(stop);
}

TEST_CASE("net-config-testing: finish ends the tasks, or the program with the reason") {
  struct sleeper {
    static task<void> run(exec::executor& loop, io::cancel_token stop) {
      (void)co_await loop.sleep_for(seconds(7200), stop);
    }
  };
  office place;
  io::cancel_source stop;
  place.loop.spawn(sleeper::run(place.loop, stop.token()));
  place.finish(stop);
  CHECK(place.run_to_the_end());
  const auto [ended, why] = testing::panics_with([] {
    office other;
    io::cancel_source never_given;
    other.loop.spawn(sleeper::run(other.loop, {}));
    other.finish(never_given);
  });
  CHECK(ended);
  CHECK(why.contains("still runs, an hour after its stop was requested"));
}

namespace {
task<void> sleeps(net::machine<net::testing::pluggable_card>& on, time::duration each) {
  do
    (void)co_await on.loop().sleep_for(seconds(3600));
  while (each > seconds(3600));
  on.tell("done");
}
} // namespace

TEST_CASE("net-config-testing: a program on an office_board that never ends is told so") {
  office place;
  net::testing::office_board board(place);
  net::machine net(board);
  net::run(net, [](auto& on) { return sleeps(on, seconds(1)); });
  REQUIRE(board.told().size() == 1);
  CHECK_EQ(board.told()[0], "done");
  const auto [ended, why] = testing::panics_with([] {
    office other;
    net::testing::office_board there(other);
    net::machine machine(there);
    net::run(machine, [](auto& on) { return sleeps(on, seconds(7200)); });
  });
  CHECK(ended);
  CHECK(why.contains("the program has not ended after a day"));
}

TEST_CASE("net-config-testing: a task that goes round without waiting ends the test with the "
          "reason") {
  const auto goes_round = [](auto let_go_by) {
    return testing::panics_with([&] {
      testing::limit_child(10);
      office place;
      struct restless {
        static task<void> run(exec::executor& loop) {
          while (true)
            co_await loop.yield();
        }
      };
      place.loop.spawn(restless::run(place.loop));
      let_go_by(place);
    });
  };
  const auto [ended, why] = goes_round([](office& place) { place.run_for(seconds(1)); });
  CHECK(ended);
  CHECK(why.contains("a task goes round without waiting"));
  const auto at_the_end = goes_round([](office& place) { (void)place.run_to_the_end(); });
  CHECK(at_the_end.second.contains("a task goes round without waiting"));
}
