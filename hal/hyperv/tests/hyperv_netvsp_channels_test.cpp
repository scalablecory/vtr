// An adapter with several channels on the simulated host (testing/netvsp_model.hpp), driven by
// hand: what the host gives, each fault planted, and what a guest must not do. No driver runs
// here; these cases say what the model does, so that a driver's test on it means something.
#include "hand_guest.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {
using model::hand_guest;
using model::ipv4_frame;
using model::numbered;
using model::words;
namespace time = vtr::time;
using numbers = std::vector<std::uint32_t>;

const std::string ok = "ok";

// A table of 16 entries over `channels`.
numbers even(std::uint32_t channels) {
  numbers out(16);
  for (std::uint32_t i = 0; i < out.size(); ++i)
    out[i] = i % channels;
  return out;
}
// Sixteen flows arrive, and all of them are read: the channel of each, flow by flow.
numbers where(hand_guest& guest, std::uint8_t protocol = 6) {
  numbers out(16, 99);
  for (std::uint32_t flow = 0; flow < out.size(); ++flow) {
    guest.port.arrive(numbered(flow, protocol));
    guest.turn();
    const numbers came = guest.channels_of_frames();
    if (came.size() == 1)
      out[flow] = came[0];
  }
  return out;
}
// Where the table says that each of them goes.
numbers by_table(const hand_guest& guest, std::uint8_t protocol = 6) {
  numbers out(16);
  for (std::uint32_t flow = 0; flow < out.size(); ++flow)
    out[flow] = guest.port.spread.table[guest.port.spread.hash(numbered(flow, protocol)).value() %
                                        guest.port.spread.table.size()];
  return out;
}
} // namespace

// --- what the host gives ----------------------------------------------------------------

TEST_CASE("channels: the host gives those asked for, and offers them after its answer") {
  hand_guest guest;
  guest.port.offered_after[3] = time::milliseconds(20);
  guest.start();
  CHECK(guest.further_offers().empty()); // none unasked
  CHECK(guest.say({133, 1, 3}).value_or(words{}) == words({133, 1, 3, 0, 0, 0, 0, 0}));
  CHECK(guest.port.asked_for == numbers({3}));
  CHECK(guest.further_offers() == numbers({1, 2}));
  guest.turn(time::milliseconds(20));
  CHECK(guest.further_offers() == numbers({1, 2, 3}));
  const auto first = guest.bus->find_offer(vtr::hyperv::network_class);
  CHECK(guest.further_offer(1)->instance == first->instance);
  CHECK(guest.further_offer(1)->relid != first->relid);
  for (std::uint32_t number = 1; number <= 3; ++number)
    CHECK_EQ(guest.open_further(number), ok);
}

TEST_CASE("channels: a host refuses, and may be asked again") {
  hand_guest guest;
  guest.port.channels_status = 2;
  guest.start();
  CHECK(guest.say({133, 1, 7}).value_or(words{}) == words({133, 2, 0, 0, 0, 0, 0, 0}));
  guest.turn(time::seconds(2));
  CHECK(guest.further_offers().empty());
  guest.port.channels_status = 1;
  CHECK_EQ(guest.say({133, 1, 1}).value_or(words(8))[1], 1u);
  CHECK(guest.further_offers() == numbers({1}));
}

TEST_CASE("channels: a host gives fewer than were asked for, and says so") {
  hand_guest guest;
  guest.port.most_further = 2;
  guest.start();
  CHECK_EQ(guest.say({133, 1, 7}).value_or(words(8))[2], 2u);
  guest.turn(time::seconds(2));
  CHECK(guest.further_offers() == numbers({1, 2}));
}

TEST_CASE("channels: a host promises more than it ever offers") {
  hand_guest guest;
  guest.port.says_it_gives = 5;
  guest.port.most_further = 4;
  guest.port.never_offered = {2};
  guest.start();
  CHECK_EQ(guest.say({133, 1, 7}).value_or(words(8))[2], 5u);
  guest.turn(time::seconds(100));
  CHECK(guest.further_offers() == numbers({1, 3, 4}));
}

TEST_CASE("channels: an answer that comes late, and one that never comes") {
  hand_guest guest;
  guest.port.channels_answered_after = time::seconds(3);
  guest.start();
  CHECK(!guest.say({133, 1, 2}).has_value());
  const std::uint64_t asked = guest.transactions;
  guest.turn(time::milliseconds(2900));
  CHECK(!guest.answer_to(asked).has_value());
  CHECK(guest.further_offers().empty());
  guest.turn(time::milliseconds(200));
  CHECK_EQ(guest.answer_to(asked).value_or(words(8))[2], 2u);
  CHECK(guest.further_offers() == numbers({1, 2}));

  hand_guest other;
  other.port.mute_nvsp = {133};
  other.start();
  CHECK(!other.say({133, 1, 2}).has_value());
  other.turn(time::seconds(100));
  CHECK(!other.answer_to(other.transactions).has_value());
  CHECK(other.further_offers().empty());
}

TEST_CASE("channels: what is late does not come to the next guest") {
  hand_guest guest;
  guest.port.channels_answered_after = time::seconds(3);
  guest.start();
  (void)guest.say({133, 1, 2});
  guest.leave();
  guest.start();
  guest.turn(time::seconds(5));
  CHECK(guest.further_offers().empty());
}

TEST_CASE("channels: an OPEN that is refused, and one that is not answered") {
  hand_guest guest;
  guest.start();
  guest.port.further(1).refuse_open = true;
  guest.port.further(2).mute = {model::channel_message_type::open};
  (void)guest.say({133, 1, 3});
  const std::string refused = guest.open_further(1), silent = guest.open_further(2);
  CHECK(refused != ok && silent != ok && refused != silent);
  CHECK_EQ(guest.open_further(3), ok);
  // A table names those that are open, whatever their numbers.
  CHECK_EQ(guest.set_table({0, 3}).value_or(9), 0u);
}

TEST_CASE("channels: a teardown of one is never answered, and those of the others are") {
  hand_guest guest;
  guest.start_with(3);
  guest.port.further(1).mute = {model::channel_message_type::gpadl_teardown};
  CHECK_EQ(guest.close_lane(2), ok);
  CHECK_EQ(guest.close_lane(1), model::said(vtr::hyperv::error::host_timeout));
  CHECK_EQ(guest.bus->withheld_pages(), std::size_t{8}); // its rings stay with the bus
  CHECK_EQ(guest.close_lane(0), ok);
  CHECK_EQ(guest.bus->withheld_pages(), std::size_t{8});
  guest.port.further(1).mute.clear(); // too late: what was not said is not said later
  guest.turn(time::seconds(100));
  CHECK_EQ(guest.bus->withheld_pages(), std::size_t{8});
}

TEST_CASE("channels: a GPADL of one is never answered") {
  hand_guest guest;
  guest.start();
  guest.port.further(1).mute = {model::channel_message_type::gpadl_header};
  (void)guest.say({133, 1, 2});
  CHECK_EQ(guest.open_further(1), model::said(vtr::hyperv::error::host_timeout));
  CHECK_EQ(guest.open_further(2), ok);
}

TEST_CASE("channels: one question of RNDIS is not answered, late or twice, and the others are") {
  hand_guest guest;
  guest.start_with(2);
  const std::uint32_t table = 0x00010204;
  guest.port.mute_rndis = {table};
  CHECK(!guest.set_table(even(2)).has_value());
  CHECK(!guest.port.spread.hashing); // nor taken
  CHECK_EQ(guest.set_filter(1).value_or(9), 0u);
  guest.port.mute_rndis.clear();

  guest.port.late_rndis = {{table, time::seconds(12)}};
  CHECK(!guest.set_table(even(2)).has_value());
  CHECK(guest.port.spread.hashing); // taken at once, and said later
  CHECK_EQ(guest.set_filter(1).value_or(9), 0u);
  const std::size_t before = guest.controls.size();
  guest.turn(time::milliseconds(11900));
  CHECK_EQ(guest.controls.size(), before);
  guest.turn(time::milliseconds(200));
  REQUIRE(guest.controls.size() == before + 1);
  CHECK_EQ(guest.controls.back()[2], guest.requests - 1); // the table's, not the filter's

  guest.port.late_rndis.clear();
  guest.port.twice_rndis = {5};
  CHECK_EQ(guest.set_filter(1).value_or(9), 0u); // by the message's type
  CHECK_EQ(guest.controls.size(), before + 3);
  guest.port.twice_rndis = {table};
  CHECK_EQ(guest.set_filter(1).value_or(9), 0u);
  CHECK_EQ(guest.controls.size(), before + 4);
}

TEST_CASE("channels: a late answer of RNDIS does not come to the next guest") {
  hand_guest guest;
  guest.start_with(2);
  guest.port.late_rndis = {{0x00010204, time::seconds(5)}};
  CHECK(!guest.set_table(even(2)).has_value());
  guest.leave();
  guest.start();
  const std::size_t before = guest.controls.size();
  guest.turn(time::seconds(10));
  CHECK_EQ(guest.controls.size(), before);
}

// --- frames -----------------------------------------------------------------------------

TEST_CASE("channels: every frame comes on the first until there is a table, then as it says") {
  hand_guest guest;
  guest.start_with(4);
  CHECK(where(guest) == numbers(16, 0));
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  const numbers spread = where(guest);
  CHECK(spread == by_table(guest));
  for (std::uint32_t number = 0; number < 4; ++number)
    CHECK(std::ranges::count(spread, number) != 0);
}

TEST_CASE("channels: frames that come together keep their order on each channel") {
  hand_guest guest;
  guest.port.messages_per_range = 2;
  guest.port.whole_sections = false;
  guest.port.data_at = 44;
  guest.start_with(3);
  CHECK_EQ(guest.set_table(even(3)).value_or(9), 0u);
  std::vector<model::frame_bytes> together;
  for (std::uint32_t i = 0; i < 24; ++i) {
    together.push_back(numbered(i % 8));
    together.back().back() = static_cast<std::byte>(i);
  }
  guest.port.arrive(together);
  guest.turn();
  CHECK_EQ(guest.frames.size(), together.size());
  std::vector<int> last(8, -1);
  for (const auto& each : guest.frames) {
    const int i = std::to_integer<int>(each.bytes.back());
    CHECK(last[static_cast<std::size_t>(i % 8)] < i);
    last[static_cast<std::size_t>(i % 8)] = i;
  }
}

TEST_CASE("channels: a table that is taken and not obeyed") {
  hand_guest guest;
  guest.start_with(4);
  guest.port.spread.obeys = model::switch_spread::obedience::first_channel;
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  CHECK(where(guest) == numbers(16, 0));
  guest.port.spread.obeys = model::switch_spread::obedience::next_entry;
  const numbers off = where(guest), said = by_table(guest);
  for (std::size_t flow = 0; flow < off.size(); ++flow)
    CHECK_EQ(off[flow], (said[flow] + 1) % 4);
}

TEST_CASE("channels: UDP goes by its ports though the host names no hash of it") {
  hand_guest guest;
  guest.start_with(4);
  words question = {0x00120288, 0, 0, 0, 0};
  const auto said =
      guest.query(0x00010203, std::as_bytes(std::span(question)).first(18)).value_or(words(12));
  CHECK_EQ(said[3], 0u);
  CHECK_EQ(said[4], 18u);
  CHECK_EQ(said[7], 0x301u); // TCP's two, and none of UDP's
  CHECK_EQ(said[9], 64u);
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  const numbers spread = where(guest, 17);
  CHECK(spread == by_table(guest, 17));
  CHECK(std::ranges::count(spread, spread[0]) < 16);
  // One that has no such hash: all of an address pair on one channel.
  guest.port.spread.udp = model::switch_spread::udp_hash::by_addresses;
  const numbers together = where(guest, 17);
  CHECK_EQ(std::ranges::count(together, together[0]), 16);
}

TEST_CASE("channels: a host that refuses UDP's kinds takes the table without them") {
  hand_guest guest;
  guest.port.spread.takes_udp = false;
  guest.start_with(2);
  CHECK_EQ(guest.set_table(even(2), model::tcp_kinds | model::udp_kinds).value_or(9), 0xc00000bbu);
  CHECK(!guest.port.spread.hashing);
  CHECK(guest.send_tables().empty());
  CHECK_EQ(guest.set_table(even(2)).value_or(9), 0u);
  CHECK(guest.port.spread.hashing);
}

TEST_CASE("channels: capabilities and the table can be refused, or not answered") {
  hand_guest guest;
  guest.port.rndis_status = {{0x00010203, 0xc00000bb}, {0x00010204, 0xc0000001}};
  guest.start_with(2);
  CHECK_EQ(guest.query(0x00010203, {}).value_or(words(4))[3], 0xc00000bbu);
  CHECK_EQ(guest.set_table(even(2)).value_or(9), 0xc0000001u);
  CHECK(!guest.port.spread.hashing);
  guest.port.rndis_status.clear();
  guest.port.mute_rndis = {4, 5};
  CHECK(!guest.query(0x00010203, {}).has_value());
  CHECK(!guest.set_table(even(2)).has_value());
}

TEST_CASE("channels: after each table the host says where to send") {
  hand_guest guest;
  guest.start_with(4);
  CHECK(guest.send_tables().empty());
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  auto tables = guest.send_tables();
  REQUIRE(tables.size() == 1);
  CHECK(tables[0] == numbers({1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0}));
  // As the real one: hashing off gives a table of nothing, and on again a new one.
  CHECK_EQ(guest.set(0x00010204, model::parameters(even(4), model::tcp_kinds, 0x10)).value_or(9),
           0u);
  CHECK_EQ(guest.set_table(even(2)).value_or(9), 0u);
  tables = guest.send_tables();
  REQUIRE(tables.size() == 2);
  CHECK(tables[0] == numbers(16, 0));
  CHECK_EQ(tables[1][0], 1u);

  guest.port.zeros_first = true; // both for one table
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  tables = guest.send_tables();
  REQUIRE(tables.size() == 2);
  CHECK(tables[0] == numbers(16, 0));
  CHECK_EQ(tables[1][0], 1u);

  guest.port.mute_send_table = true;
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  CHECK(guest.send_tables().empty());
  guest.port.say_send_table(numbers(16, 2)); // in the middle of nothing
  guest.turn();
  CHECK(guest.send_tables() == std::vector<words>({words(16, 2)}));
}

TEST_CASE("channels: a frame goes out on any, and its packet is completed there") {
  hand_guest guest;
  guest.start_with(3);
  for (const int number : {2, 0, 1, 2}) {
    const auto on = static_cast<std::uint32_t>(number);
    const std::uint64_t id = guest.send_frame(numbered(on), on);
    CHECK_EQ(guest.answer_to(id).value_or(words(2))[1], 1u);
    CHECK_EQ(guest.got.back().channel, on);
  }
  CHECK(guest.port.sent_on == numbers({2, 0, 1, 2}));
  CHECK(guest.port.sent[0] == numbered(2));
  guest.port.hold_sends = true;
  const std::uint64_t held = guest.send_frame(numbered(7), 1);
  CHECK(!guest.answer_to(held).has_value());
  guest.port.release_sends();
  guest.turn();
  CHECK_EQ(guest.got.back().channel, 1u);
  CHECK_EQ(guest.got.back().transaction, held);
}

TEST_CASE("channels: the receive buffer is anybody's, or in equal shares") {
  for (const bool divided : {false, true}) {
    hand_guest guest;
    guest.port.divides_buffer = divided;
    guest.start_with(4);
    CHECK_EQ(guest.set_table({1, 1}).value_or(9), 0u);
    guest.completes = false;
    const std::size_t all = guest.port.sections();
    for (std::size_t i = 0; i < all + 5; ++i)
      guest.port.arrive(numbered(1));
    guest.turn();
    CHECK_EQ(guest.frames.size(), divided ? all / 4 : all);
    CHECK_EQ(static_cast<std::size_t>(guest.port.no_section), all + 5 - guest.frames.size());
    // Another channel still has its own.
    CHECK_EQ(guest.port.sections_lent(), guest.frames.size());
    guest.complete_all();
    CHECK_EQ(guest.port.sections_lent(), std::size_t{0});
  }
}

// --- the going --------------------------------------------------------------------------

TEST_CASE("channels: one is taken away, and its frames are lost while the others go on") {
  hand_guest guest;
  guest.start_with(4);
  CHECK_EQ(guest.set_table(even(4)).value_or(9), 0u);
  guest.completes = false;
  std::uint32_t of_two = 0;
  while (guest.port.spread.channel_of(numbered(of_two)) != 2)
    ++of_two;
  guest.port.arrive(numbered(of_two));
  guest.turn();
  CHECK_EQ(guest.port.sections_lent(), std::size_t{1});
  guest.completes = true;
  guest.port.take_away(2);
  guest.turn();
  CHECK_EQ(guest.port.sections_lent(), std::size_t{0}); // the host has its part back
  CHECK(guest.lanes[2]->ended());
  CHECK(!guest.lanes[0]->ended() && !guest.lanes[1]->ended() && !guest.lanes[3]->ended());
  guest.uncompleted.clear();
  guest.frames.clear();
  const numbers now = where(guest), said = by_table(guest);
  for (std::size_t flow = 0; flow < now.size(); ++flow)
    CHECK_EQ(now[flow], said[flow] == 2 ? 99u : said[flow]);
  CHECK_EQ(guest.port.no_channel, static_cast<std::uint64_t>(std::ranges::count(said, 2u)));
  CHECK_EQ(guest.close_lane(2), ok);
  // A table without it brings its flows back.
  CHECK_EQ(guest.set_table({0, 1, 3, 1}).value_or(9), 0u);
  CHECK_EQ(std::ranges::count(where(guest), 99u), 0);
}

TEST_CASE("channels: the whole adapter is taken away, the further channels first or not at all") {
  hand_guest guest;
  guest.start_with(3);
  guest.port.take_all_away();
  guest.turn();
  for (const auto& lane : guest.lanes)
    CHECK(lane->ended());
  guest.leave();
  guest.host.add(guest.port.device);
  guest.turn();
  guest.start_with(3);
  guest.port.take_away(0); // and with it the others
  guest.turn();
  for (const auto& lane : guest.lanes)
    CHECK(lane->ended());
}

TEST_CASE("channels: when the first closes the others are withdrawn, and offered to the next") {
  hand_guest guest;
  guest.start_with(3);
  CHECK_EQ(guest.set_table(even(3)).value_or(9), 0u);
  const std::uint32_t before = guest.further_offer(1)->serial;
  guest.leave();
  CHECK(guest.further_offers().empty());
  guest.start_with(2);
  CHECK(guest.further_offer(1)->serial != before);
  CHECK(where(guest) == numbers(16, 0)); // no table is left over
}

TEST_CASE("channels: a host that keeps the others' offers when the first closes") {
  hand_guest guest;
  guest.port.keeps_further = true;
  guest.start_with(3);
  const std::uint32_t before = guest.further_offer(1)->serial;
  guest.leave();
  CHECK(guest.further_offers() == numbers({1, 2}));
  guest.start();
  CHECK_EQ(guest.say({133, 1, 3}).value_or(words(8))[2], 3u);
  guest.turn(time::seconds(5));
  CHECK(guest.further_offers() == numbers({1, 2, 3})); // the third is new, and
  CHECK_EQ(guest.further_offer(1)->serial, before);    // the others are the old ones
  CHECK_EQ(guest.open_further(1), ok);
  guest.port.take_away(0); // the adapter's own end takes all of them
  guest.turn();
  CHECK(guest.further_offers().empty());

  hand_guest other;
  other.port.keeps_further = true;
  other.start_with(2);
  CHECK_EQ(other.disconnect(), ok);
  other.lanes.clear();
  CHECK_EQ(other.connect(), ok);
  other.turn();
  CHECK(other.further_offers().empty()); // a guest that left is forgotten
}

TEST_CASE("channels: a guest that leaves the bus with all of them open breaks no rule") {
  hand_guest guest;
  guest.start_with(4);
  CHECK_EQ(guest.disconnect(), ok);
  for (const auto& lane : guest.lanes)
    CHECK(lane->ended());
  guest.lanes.clear();
  CHECK_EQ(guest.connect(), ok);
  guest.turn();
  CHECK(guest.further_offers().empty()); // but the first is there
  CHECK(guest.bus->find_offer(vtr::hyperv::network_class).has_value());
  CHECK_EQ(guest.bus->unexpected(), std::uint64_t{0});
}

TEST_CASE("channels: a guest that starts anew hears nothing of its old channels") {
  hand_guest guest;
  guest.start_with(4);
  guest.begin_anew();
  CHECK_EQ(guest.connect(), ok);
  guest.turn();
  CHECK(guest.further_offers().empty());
  CHECK_EQ(guest.bus->unexpected(), std::uint64_t{0});
  guest.start_with(2);
}

TEST_CASE("channels: given up without a wait, the further ones are closed at once") {
  hand_guest guest;
  guest.start_with(4);
  const auto closes = [&] { return guest.host.count(model::channel_message_type::close); };
  const vtr::hyperv::guid adapter = guest.port.device.instance;
  vtr::hyperv::guid other = adapter;
  other.bytes[15] ^= std::uint8_t{1};
  for (std::uint32_t number = 1; number < 4; ++number) {
    guest.bus->give_up(*guest.lanes[number]);
    CHECK(guest.bus->holds(guest.lanes[number]->rings_share()));
  }
  CHECK_EQ(closes(), std::size_t{0});
  CHECK(guest.bus->post_further_closes(other));
  CHECK_EQ(closes(), std::size_t{0});
  CHECK(guest.bus->post_further_closes(adapter));
  CHECK_EQ(closes(), std::size_t{3});
  guest.lanes[0].reset();
  guest.turn(time::seconds(1));
  CHECK_EQ(closes(), std::size_t{4});
  CHECK(guest.host.violations.empty());
  for (std::uint32_t number = 1; number < 4; ++number)
    CHECK(!guest.bus->holds(guest.lanes[number]->rings_share()));
  guest.bus->give_up(*guest.lanes[1]); // a second time is none
  guest.lanes.clear();
}

TEST_CASE("channels: a host without room for a CLOSE is asked again later") {
  hand_guest guest;
  guest.start_with(3);
  const vtr::hyperv::guid adapter = guest.port.device.instance;
  guest.host.busy_posts = 2;
  guest.lanes[1].reset();
  guest.lanes[2].reset();
  CHECK(!guest.bus->post_further_closes(adapter));
  const std::uint64_t tries = guest.host.posts;
  CHECK(!guest.bus->post_further_closes(adapter)); // not before its time
  CHECK_EQ(guest.host.posts, tries);
  guest.turn(time::milliseconds(50));
  CHECK(guest.bus->post_further_closes(adapter));
  CHECK_EQ(guest.host.count(model::channel_message_type::close), std::size_t{2});
}

TEST_CASE("channels: the CLOSEs of a connection that is over go to nobody") {
  hand_guest guest;
  guest.start_with(3);
  const vtr::hyperv::guid adapter = guest.port.device.instance;
  guest.host.busy_posts = 1; // so the CLOSE is still due when the guest leaves the bus
  guest.lanes[1].reset();
  CHECK(!guest.bus->post_further_closes(adapter));
  CHECK_EQ(guest.disconnect(), ok);
  const std::size_t before = guest.host.count(model::channel_message_type::close);
  guest.lanes.clear();
  CHECK_EQ(guest.connect(), ok);
  CHECK(guest.bus->post_further_closes(adapter));
  CHECK_EQ(guest.host.count(model::channel_message_type::close), before);
  guest.start_with(2);
}

TEST_CASE("channels: the newest offer of a number counts, and none from before a request") {
  hand_guest guest;
  guest.start_with(3);
  const vtr::hyperv::guid adapter = guest.port.device.instance;
  vtr::hyperv::guid other = adapter;
  other.bytes[15] ^= std::uint8_t{1};
  const auto first = guest.bus->find_further(adapter, 1, 0);
  REQUIRE(first.has_value());
  CHECK_EQ(first->subchannel, std::uint16_t{1});
  CHECK(!guest.bus->find_further(adapter, 3, 0).has_value());
  CHECK(!guest.bus->find_further(other, 1, 0).has_value());
  CHECK(guest.bus->find_further(adapter, 1, first->serial).has_value());
  CHECK(!guest.bus->find_further(adapter, 1, first->serial + 1).has_value());
  CHECK(!guest.bus->find_further(adapter, 1, guest.bus->next_serial()).has_value());
  model::host_device again; // the same number once more
  again.type = guest.port.device.type;
  again.instance = adapter;
  again.subchannel = 1;
  guest.host.add(again);
  guest.turn();
  const auto second = guest.bus->find_further(adapter, 1, 0);
  REQUIRE(second.has_value());
  CHECK(second->serial > first->serial);
  guest.host.rescind(again);
  guest.turn();
  const auto left = guest.bus->find_further(adapter, 1, 0);
  REQUIRE(left.has_value());
  CHECK_EQ(left->serial, first->serial);
  guest.port.take_away(1); // the bus still has the offer, as the channel is open
  guest.turn();
  CHECK(!guest.bus->find_further(adapter, 1, 0).has_value());
  guest.turn(time::seconds(20)); // the bus releases it while `again` is there
}

// --- what a guest must not do -----------------------------------------------------------

TEST_CASE("channels: a request out of place is a breach") {
  const std::string out = "a request for channels out of place";
  hand_guest old;
  old.start(0x40000);
  CHECK(!old.say({133, 1, 1}).has_value()); // before version 5 there is none
  CHECK(old.breach(out));

  hand_guest guest;
  guest.start();
  for (const words& bad : {words{133, 2, 1}, words{133, 1, 0}}) {
    CHECK(!guest.say(bad).has_value());
    CHECK(guest.breach(out));
  }
  (void)guest.say({133, 1, 1}, false);
  CHECK(guest.breach(out));
  CHECK(guest.say({133, 1, 1}).has_value());
  CHECK(!guest.say({133, 1, 1}).has_value()); // a second time
  CHECK(guest.breach(out));
}

TEST_CASE("channels: the first closed before the others is a breach") {
  hand_guest guest;
  guest.start_with(2);
  CHECK_EQ(guest.close_lane(0), ok);
  CHECK(guest.breach("the first channel closed before the others"));
  guest.turn();
  CHECK(guest.lanes[1]->ended());
}

TEST_CASE("channels: a packet completed on another channel is a breach, and stays lent") {
  hand_guest guest;
  guest.start_with(2);
  CHECK_EQ(guest.set_table({1, 1}).value_or(9), 0u);
  guest.completes = false;
  guest.port.arrive(numbered(1));
  guest.turn();
  REQUIRE(guest.uncompleted.size() == 1);
  guest.complete(guest.uncompleted[0], 0);
  guest.turn();
  CHECK(guest.breach("a completion on another channel than the packet's"));
  CHECK_EQ(guest.port.sections_lent(), std::size_t{1});
}

TEST_CASE("channels: a message of the adapter's on a further channel is a breach") {
  const std::string out = "a message of the adapter's on a further channel";
  hand_guest guest;
  guest.start_with(2);
  CHECK(!guest.say({133, 1, 1}, true, 1).has_value());
  CHECK(guest.breach(out));
  std::array<std::byte, 64> keepalive{};
  (void)guest.send(std::span(keepalive).first(vtr::hyperv::write_rndis_keepalive(keepalive, 9)),
                   true, 1);
  CHECK(guest.breach(out));
  CHECK(guest.port.keepalives_heard.empty());
}

TEST_CASE("channels: a table that names a closed channel is a breach, and is not taken") {
  hand_guest guest;
  guest.start();
  (void)guest.say({133, 1, 2});
  CHECK_EQ(guest.open_further(1), ok);
  CHECK_EQ(guest.set_table({0, 2}).value_or(9), 0xc0010015u);
  CHECK(guest.breach("a table for receiving that names a channel which is not open"));
  CHECK(!guest.port.spread.hashing);
  CHECK(guest.send_tables().empty());
  // Nor a question without the structure's head.
  words nothing(5);
  CHECK(!guest.query(0x00010203, std::as_bytes(std::span(nothing)).first(18)).has_value());
  CHECK(guest.breach("a malformed question for what the switch can spread"));
}
