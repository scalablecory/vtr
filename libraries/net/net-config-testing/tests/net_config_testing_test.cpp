// net_config_testing_test: the office itself. What its servers do is shown by net_config_test,
// which has each of their manners as its cause.
#include <cstdint>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>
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
