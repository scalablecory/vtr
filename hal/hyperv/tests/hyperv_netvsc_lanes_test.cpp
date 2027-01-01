// An adapter with a channel for each core, on the simulated switch port: the packet contract on a
// further lane, and the start, wait by wait, with each thing that the host may do. The end is in
// hyperv_netvsc_lanes_end_test.cpp.
#include "hand_guest.hpp"
#include "lanes_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using model::frame_bytes;
using model::lanes_fixture;
using model::numbered;
using model::said;
using model::words;
using vtr::hyperv::error;
using vtr::hyperv::lane_state;
using vtr::hyperv::netvsc_error;
namespace io = vtr::io;
namespace time = vtr::time;
using numbers = std::vector<std::uint32_t>;

const std::string ok = "ok";
constexpr std::uint32_t asks_capabilities = 0x0001'0203, sets_parameters = 0x0001'0204,
                        sets_filter = 0x0001'010e;

// The packet contract's fixture, over one further lane.
struct lane_contract : lanes_fixture<2> {
  using device_type = vtr::hyperv::netvsc_further;
  std::unique_ptr<vtr::fixed_buffer_pool<2048, 32>> pool =
      std::make_unique<vtr::fixed_buffer_pool<2048, 32>>();
  std::uint32_t number;

  explicit lane_contract(std::uint32_t lane) : number(lane) {
    CHECK_EQ(start_all(), ok);
    pass(time::milliseconds(1));
    port.spread.only = number;
  }
  ~lane_contract() {
    CHECK_EQ(stop(), ok);
    settle();
  }
  vtr::hyperv::netvsc_further& device() { return lane(number); }
  vtr::task<void> inject(std::span<const std::byte> bytes) {
    port.arrive(frame_bytes(bytes.begin(), bytes.end()));
    co_return;
  }
  vtr::task<std::size_t> capture(std::span<std::byte> out) {
    if (port.sent.empty())
      co_return 0;
    const frame_bytes next = std::move(port.sent.front());
    port.sent.pop_front();
    std::ranges::copy(next, out.begin());
    (void)co_await ex.sleep_for(time::microseconds(1)); // its completion is taken meanwhile
    co_return next.size();
  }
  vtr::lease buffer() { return pool->try_acquire(); }
  std::size_t buffers_free() const { return pool->available(); }
  void fail_device() { host.rescind(port.further(number)); }
  bool run(vtr::task<void> work) {
    run_all(std::move(work));
    return true;
  }
};

// Sixty-four flows come from outside: how many frames each core gets, itself or through another.
template <std::size_t Further>
numbers flows(lanes_fixture<Further>& guest, std::uint8_t protocol = 6) {
  numbers out(Further + 1);
  for (std::uint32_t flow = 0; flow < 64; ++flow) {
    guest.port.arrive(numbered(flow, protocol));
    if (flow % 8 != 7) // fewer at once than a lane has places
      continue;
    guest.pass(time::milliseconds(1));
    for (std::uint32_t core = 0; core <= Further; ++core)
      out[core] += static_cast<std::uint32_t>(guest.take(core).size());
  }
  return out;
}
std::uint32_t sum(const numbers& of) {
  std::uint32_t out = 0;
  for (const std::uint32_t each : of)
    out += each;
  return out;
}
// Each core sends a frame: the channels they went on.
template <std::size_t Further>
numbers senders(lanes_fixture<Further>& guest) {
  guest.port.sent_on.clear();
  for (std::uint32_t core = 0; core <= Further; ++core)
    if (guest.nic->lane_of(static_cast<std::uint16_t>(core)) == core)
      CHECK_EQ(guest.send(core), std::string("sent"));
  guest.pass(time::milliseconds(1));
  return guest.port.sent_on;
}
template <std::size_t Further>
void works_with(lanes_fixture<Further>& guest, std::size_t further, bool spreads) {
  CHECK(guest.nic->running());
  CHECK_EQ(guest.nic->further_channels(), further);
  CHECK_EQ(guest.nic->spreads(), spreads);
  const numbers got = flows(guest);
  CHECK_EQ(sum(got), 64u);
  if (!spreads)
    CHECK_EQ(got[0], 64u);
  CHECK_EQ(senders(guest).size(), further + 1);
}

} // namespace

TEST_CASE("the packet contract holds on a further lane") {
  for (const std::uint32_t lane : {1u, 2u})
    for (const char* const name : io::testing::packet_case_names) {
      lane_contract fixture(lane);
      const io::testing::report r = io::testing::run_packet_case(fixture, name);
      CHECK_EQ(std::string(name) + ": " + (r.ok() ? "ok" : r.expr), std::string(name) + ": ok");
    }
}

TEST_CASE("a further lane says how many frames find a place, and that one that ended has room") {
  lanes_fixture<2> guest;
  CHECK(guest.lane(1).has_room(1000)); // it doesn't run: try_transmit() says so
  REQUIRE(guest.start_all() == ok);
  guest.pass(time::milliseconds(1));
  const std::size_t places = guest.slots.sends;
  guest.port.hold_sends = true;
  guest.port.channel(1)->paused = true;
  CHECK(guest.lane(1).has_room(places));
  CHECK(!guest.lane(1).has_room(places + 1));
  for (std::size_t i = 0; i < places; ++i) {
    CHECK(guest.lane(1).has_room(1));
    CHECK_EQ(guest.send(1), std::string("sent"));
  }
  CHECK(!guest.lane(1).has_room(1));
  CHECK(guest.lane(2).has_room(places)); // each lane by itself
  guest.host.resume(*guest.port.channel(1));
  guest.pass(time::milliseconds(1));
  CHECK(!guest.lane(1).has_room(1)); // read, and not completed
  guest.port.release_sends(1);
  guest.pass(time::milliseconds(1));
  CHECK(guest.lane(1).has_room(1));
  CHECK(!guest.lane(1).has_room(2));
  guest.port.release_sends();
  guest.port.hold_sends = false;
  guest.pass(time::milliseconds(1));
  CHECK(guest.lane(1).has_room(places));
}

TEST_CASE("a further lane counts each frame as one that lies over two pages") {
  alignas(4096) static std::array<std::byte, 8192> pages;
  lanes_fixture<2> guest;
  guest.slots.sends = 118; // the smallest packets that fill the ring
  REQUIRE(guest.start_all() == ok);
  guest.pass(time::milliseconds(1));
  guest.port.channel(1)->paused = true;
  std::size_t sent = 0;
  const auto send = [&] {
    const lanes_fixture<2>::acting as(guest, 1);
    vtr::lease frame = vtr::lease::borrow(std::span(pages).subspan(4096 - 700, 1400));
    frame.commit(1400);
    return guest.lane(1).try_transmit(std::move(frame)).has_value();
  };
  for (; guest.lane(1).has_room(1) && sent < guest.slots.sends; ++sent)
    REQUIRE(send());
  CHECK(sent < guest.slots.sends);
  std::size_t more = 0; // it says no fewer than it has to
  while (send())
    ++more;
  CHECK(more < sent / 2);
  guest.host.resume(*guest.port.channel(1));
  guest.pass(time::milliseconds(1));
  CHECK_EQ(guest.lane(1).sending(), 0u);
}

TEST_CASE("each core gets the frames of its entries, and sends on its own channel") {
  lanes_fixture<3> guest;
  REQUIRE(guest.start_all() == ok);
  CHECK(guest.port.asked_for == numbers({3}));
  CHECK_EQ(guest.nic->further_channels(), 3u);
  CHECK(guest.nic->spreads());
  REQUIRE(guest.port.spread.table.size() == 128u);
  for (std::uint32_t entry = 0; entry < 128; ++entry)
    CHECK_EQ(guest.port.spread.table[entry], entry % 4);
  CHECK(guest.port.spread.key == lanes_fixture<3>::key());
  for (std::uint16_t core = 0; core < 4; ++core)
    CHECK_EQ(guest.nic->lane_of(core), core);
  for (const std::uint8_t protocol : {std::uint8_t{6}, std::uint8_t{17}}) {
    const numbers got = flows(guest, protocol);
    CHECK_EQ(sum(got), 64u);
    for (const std::uint32_t each : got)
      CHECK(each >= 8);
  }
  CHECK(senders(guest) == numbers({0, 1, 2, 3}));
  for (std::uint32_t core = 1; core <= 3; ++core) {
    CHECK_EQ(guest.port.channel(core)->target_vp, 3 + core);
    CHECK_EQ(guest.lane(core).stats().sent, 1u);
    CHECK_EQ(guest.lane(core).stats().unexpected, 0u);
    CHECK(guest.lane(core).mac() == guest.nic->mac());
  }
}

TEST_CASE("it stops with every byte back, and starts again") {
  lanes_fixture<3> guest;
  guest.join_all();
  for (int round = 0; round < 5; ++round) {
    REQUIRE(guest.start() == ok);
    works_with(guest, 3, true);
    CHECK_EQ(guest.stop(), ok);
    CHECK(!guest.back.rings.empty() && !guest.back.receive_buffer.empty() &&
          !guest.back.work.empty() && !guest.back.records.empty());
    guest.settle();
    CHECK(guest.all_idle());
    guest.back = {};
    CHECK_EQ(guest.memory.out, 0);
    CHECK(guest.port.channel(1) == nullptr);
  }
}

// --- before the adapter is opened -------------------------------------------------------

TEST_CASE("start: a core that has not said whether it takes part is waited for") {
  lanes_fixture<3> guest;
  std::string started;
  (void)guest.offered(vtr::hyperv::network_class);
  guest.begin_start(started);
  guest.join(1);
  guest.join(3);
  guest.pass(time::seconds(100));
  CHECK_EQ(started, std::string());
  CHECK(guest.port.heard.empty());
  CHECK(guest.nic->waits_for() == std::uint16_t{2});
  guest.join(2);
  guest.pass(time::milliseconds(100));
  CHECK_EQ(started, ok);
  CHECK(!guest.nic->waits_for().has_value());
  works_with(guest, 3, true);
}

TEST_CASE("start: a core that stays out has no lane, and another has its frames") {
  lanes_fixture<3> guest;
  guest.join(1);
  guest.lane(2).stay_out();
  guest.join(3);
  REQUIRE(guest.start() == ok);
  CHECK(guest.port.asked_for == numbers({2}));
  works_with(guest, 2, true);
  CHECK_EQ(guest.nic->lane_of(1), 1);
  CHECK_EQ(guest.nic->lane_of(3), 3);
  const std::uint16_t instead = guest.nic->lane_of(2);
  CHECK(instead != 2);
  // Core 3 has the host's channel 2.
  for (std::uint32_t entry = 0; entry < 128; ++entry) {
    const std::uint32_t core = guest.nic->lane_of(static_cast<std::uint16_t>(entry % 4));
    CHECK_EQ(guest.port.spread.table[entry], core == 3 ? 2 : core);
  }
}

TEST_CASE("start: while it waits for a core, it ends when asked, or when the offer goes") {
  lanes_fixture<2> guest;
  std::string started;
  (void)guest.offered(vtr::hyperv::network_class);
  io::cancel_source stop;
  guest.begin_start(started, stop.token());
  guest.pass(time::seconds(1));
  stop.request_cancel();
  guest.pass(time::milliseconds(1));
  CHECK_EQ(started, std::string("canceled"));
  CHECK_EQ(guest.memory.out, 0);

  started.clear();
  guest.begin_start(started);
  guest.pass(time::seconds(1));
  guest.port.take_away(0);
  guest.pass(time::milliseconds(1));
  CHECK_EQ(started, said(error::offer_gone));
}

// --- the questions about the further channels -------------------------------------------

TEST_CASE("start: a host that can't have channels gives an adapter with one") {
  struct way {
    const char* name;
    void (*make)(model::netvsp&);
    std::size_t requests; // for channels
  };
  const way ways[] = {
      {"before NVSP 5", [](model::netvsp& port) { port.versions = {0x2, 0x40000}; }, 0},
      {"no word of spreading",
       [](model::netvsp& port) { port.rndis_status[asks_capabilities] = 0xc00000bb; }, 0},
      {"one queue", [](model::netvsp& port) { port.spread.queues = 1; }, 0},
      {"no queue", [](model::netvsp& port) { port.spread.queues = 0; }, 0},
      {"a table of one entry", [](model::netvsp& port) { port.spread.entries = 1; }, 0},
      {"refuses", [](model::netvsp& port) { port.channels_status = 2; }, 1},
      {"refuses, and names a number",
       [](model::netvsp& port) {
         port.channels_status = 2;
         port.says_it_gives = 3;
       },
       1},
      {"gives none", [](model::netvsp& port) { port.most_further = 0; }, 1},
      {"another answer",
       [](model::netvsp& port) {
         port.edit = [](words& message) {
           if (message[0] == 133)
             message[0] = 131;
         };
       },
       1},
      {"promises, and offers none", [](model::netvsp& port) { port.never_offered = {1, 2, 3}; }, 1},
  };
  for (const way& each : ways) {
    lanes_fixture<3> guest;
    each.make(guest.port);
    const std::string name = each.name;
    const time::instant before = guest.ex.now();
    CHECK_EQ(name + ": " + guest.start_all(), name + ": ok");
    // Offers are waited for only where some were promised.
    CHECK_EQ(guest.ex.now() - before >= time::seconds(1), name.starts_with("promises"));
    // An old host is not asked how it spreads.
    CHECK_EQ(std::ranges::count(guest.port.heard, 1004u), name.starts_with("before") ? 3 : 4);
    CHECK_EQ(guest.port.asked_for.size(), each.requests);
    for (std::uint16_t core = 0; core < 4; ++core)
      CHECK_EQ(guest.nic->lane_of(core), 0);
    works_with(guest, 0, false);
    CHECK_EQ(guest.nic->stats().unexpected, std::string(each.name) == "another answer" ? 1u : 0u);
  }
}

TEST_CASE("start: a host with fewer channels than cores gives what it has") {
  lanes_fixture<7> guest;
  guest.port.spread.queues = 4;
  REQUIRE(guest.start_all() == ok);
  CHECK(guest.port.asked_for == numbers({3}));
  works_with(guest, 3, true);
  // The cores without a channel are dealt out over the others in turn.
  numbers users(8);
  for (std::uint16_t core = 0; core < 8; ++core)
    ++users[guest.nic->lane_of(core)];
  CHECK(users == numbers({2, 2, 2, 2, 0, 0, 0, 0}));
}

TEST_CASE("start: a promise of more than was asked for is taken as what was asked for") {
  lanes_fixture<2> guest;
  guest.port.says_it_gives = 60;
  const time::instant before = guest.ex.now();
  REQUIRE(guest.start_all() == ok);
  CHECK(guest.ex.now() - before < time::seconds(1)); // and no offer beyond those waited for
  works_with(guest, 2, true);
}

TEST_CASE("start: offers that come late, not at all, or not in a row") {
  {
    lanes_fixture<3> guest;
    guest.port.offered_after = {{1, time::milliseconds(900)}, {3, time::milliseconds(400)}};
    REQUIRE(guest.start_all() == ok);
    works_with(guest, 3, true);
  }
  lanes_fixture<3> guest;
  guest.port.never_offered = {2};
  const time::instant before = guest.ex.now();
  REQUIRE(guest.start_all() == ok);
  CHECK(guest.ex.now() - before >= time::seconds(1));
  CHECK(guest.ex.now() - before < time::seconds(2));
  works_with(guest, 2, true);
  CHECK_EQ(guest.nic->lane_of(1), 1);
  CHECK_EQ(guest.nic->lane_of(2), 2);
  CHECK_EQ(guest.port.spread.table[2], 3u); // the second core has the host's channel 3

  // One that comes after the wait stays unopened.
  lanes_fixture<3> other;
  other.port.offered_after = {{2, time::milliseconds(1500)}};
  REQUIRE(other.start_all() == ok);
  other.pass(time::seconds(2));
  REQUIRE(other.port.channel(2) != nullptr);
  CHECK(!other.port.channel(2)->open);
  works_with(other, 2, true);
}

// The host says nothing to one question: the start ends, and the next one on the same offer does
// not ask any more. After a new offer it asks again.
TEST_CASE("start: a question about channels without an answer is asked once for an offer") {
  struct way {
    const char* name;
    void (*make)(model::netvsp&, bool);
  };
  const way ways[] = {
      {"what it can",
       [](model::netvsp& port, bool on) {
         port.mute_rndis =
             on ? std::set<std::uint32_t>{asks_capabilities} : std::set<std::uint32_t>{};
       }},
      {"the request",
       [](model::netvsp& port, bool on) {
         port.mute_nvsp = on ? std::set<std::uint32_t>{133} : std::set<std::uint32_t>{};
       }},
      {"an OPEN",
       [](model::netvsp& port, bool on) {
         port.further(2).mute.clear();
         if (on)
           port.further(2).mute = {vtr::hyperv::channel_message_type::open};
       }},
      {"the table",
       [](model::netvsp& port, bool on) {
         port.mute_rndis =
             on ? std::set<std::uint32_t>{sets_parameters} : std::set<std::uint32_t>{};
       }},
  };
  for (const way& each : ways) {
    lanes_fixture<3> guest;
    each.make(guest.port, true);
    guest.join_all();
    CHECK_EQ(std::string(each.name) + ": " + guest.start(),
             std::string(each.name) + ": " + said(error::host_timeout));
    CHECK_EQ(guest.stop(), ok);
    guest.settle();
    guest.port.asked_for.clear();
    CHECK_EQ(std::string(each.name) + ": " + guest.start(), std::string(each.name) + ": ok");
    CHECK(guest.port.asked_for.empty());
    works_with(guest, 0, false);
    CHECK_EQ(guest.stop(), ok);
    guest.settle();

    // The adapter is withdrawn and offered anew.
    each.make(guest.port, false);
    guest.port.take_away(0);
    guest.pass(time::seconds(1));
    guest.host.add(guest.port.device);
    guest.pass(time::seconds(1));
    CHECK_EQ(std::string(each.name) + ": " + guest.start(), std::string(each.name) + ": ok");
    works_with(guest, 3, true);
  }
}

// Each start would fail so, and there would never be a network.
TEST_CASE("start: a host that opens a channel too late is not asked for one again") {
  lanes_fixture<2> guest;
  guest.join_all();
  (void)guest.offered(vtr::hyperv::network_class);
  guest.port.offered_after = {{1, time::milliseconds(100)}};
  std::string started;
  guest.begin_start(started);
  guest.pass(time::milliseconds(50));
  guest.host.late[vtr::hyperv::channel_message_type::open] = time::seconds(11);
  guest.pass(time::milliseconds(60));
  guest.host.late.clear(); // that one answer is on its way
  guest.pass(time::seconds(10));
  CHECK_EQ(started, said(error::host_timeout));
  CHECK_EQ(guest.stop(), ok);
  guest.pass(time::seconds(5));
  CHECK_EQ(guest.host.gpadls(), 0u); // the bus has nothing of it any more
  guest.port.asked_for.clear();
  REQUIRE(guest.start() == ok);
  CHECK(guest.port.asked_for.empty());
  works_with(guest, 0, false);
}

TEST_CASE("start: an offer that the host kept from the last life is not taken") {
  lanes_fixture<2> guest;
  guest.port.keeps_further = true;
  REQUIRE(guest.start_all() == ok);
  works_with(guest, 2, true);
  CHECK_EQ(guest.stop(), ok);
  guest.settle();
  REQUIRE(guest.start() == ok);
  works_with(guest, 0, false);
}

TEST_CASE("start: a core that has not given back the frames of the last life is waited for") {
  lanes_fixture<2> guest;
  REQUIRE(guest.start_all() == ok);
  guest.pass(time::milliseconds(1));
  guest.port.hold_sends = true;
  CHECK_EQ(guest.send(1), std::string("sent"));
  std::string stopped;
  guest.begin_stop(stopped);
  for (int i = 0; i < 2000 && guest.lane(1).state() != lane_state::detached; ++i)
    guest.pass(time::milliseconds(1));
  guest.cores[0].still = true;
  guest.pass(time::milliseconds(100));
  REQUIRE(stopped == ok);
  CHECK(guest.lane(1).state() == lane_state::returned);
  guest.port.hold_sends = false;
  std::string started;
  guest.begin_start(started);
  guest.pass(time::seconds(1));
  CHECK_EQ(started, std::string());
  CHECK(guest.nic->waits_for() == std::uint16_t{1});
  guest.cores[0].still = false;
  guest.pass(time::milliseconds(100));
  CHECK_EQ(started, ok);
  CHECK_EQ(guest.lane(1).stats().send_failed, 1u);
  works_with(guest, 2, true);
}

TEST_CASE("start: a table with UDP's ports is refused, and one without is taken") {
  lanes_fixture<3> guest;
  guest.port.spread.takes_udp = false;
  REQUIRE(guest.start_all() == ok);
  works_with(guest, 3, true);
  CHECK((guest.port.spread.kinds & 0xc000) == 0);
  lanes_fixture<3> other;
  REQUIRE(other.start_all() == ok);
  CHECK((other.port.spread.kinds & 0xc000) == 0xc000);
}

TEST_CASE("start: with a table refused for good, all comes on the first channel") {
  lanes_fixture<3> guest;
  guest.port.rndis_status[sets_parameters] = 0xc0010015;
  REQUIRE(guest.start_all() == ok);
  works_with(guest, 3, false); // and every core still sends on its own
}

TEST_CASE("start: a short table is as long as the host takes") {
  lanes_fixture<3> guest;
  guest.port.spread.entries = 48;
  REQUIRE(guest.start_all() == ok);
  CHECK_EQ(guest.port.spread.table.size(), 32u);
  works_with(guest, 3, true);
}

// With three cores a table of 32 entries and one of 128 deal the same hash to different cores.
TEST_CASE("who knows the length of the table knows the core of each frame") {
  for (const std::uint16_t offered : {std::uint16_t{48}, std::uint16_t{128}}) {
    lanes_fixture<2> guest;
    guest.port.spread.entries = offered;
    REQUIRE(guest.start_all() == ok);
    const std::uint32_t entries = guest.nic->spread_entries();
    CHECK_EQ(entries, offered == 48 ? 32u : 128u);
    std::uint32_t moved = 0;
    for (std::uint32_t flow = 0; flow < 64; ++flow) {
      const auto hash = guest.port.spread.hash(numbered(flow));
      REQUIRE(hash.has_value());
      const std::uint32_t core = (*hash & (entries - 1)) % 3; // net::receive_spread::core_at
      moved += core != (*hash & 127) % 3 ? 1 : 0;
      guest.port.arrive(numbered(flow));
      guest.pass(time::microseconds(100));
      CHECK_EQ(guest.take(core).size(), 1u);
    }
    CHECK((moved > 20) == (offered == 48));
  }
  lanes_fixture<2> guest;
  guest.port.rndis_status[sets_parameters] = 0xc0010015;
  REQUIRE(guest.start_all() == ok);
  CHECK_EQ(guest.nic->spread_entries(), 0u);
}

// --- opening them -----------------------------------------------------------------------

TEST_CASE("start: a channel that can't be opened is left out") {
  {
    lanes_fixture<3> guest; // no memory for the second lane's rings, messages or records
    for (const std::size_t pages : {std::size_t{3}, std::size_t{4}, std::size_t{5}}) {
      guest.grants_left = pages;
      if (pages == 3)
        guest.join_all();
      REQUIRE(guest.start() == ok);
      works_with(guest, 1, true);
      CHECK_EQ(guest.stop(), ok);
      guest.settle();
      guest.back = {};
      CHECK_EQ(guest.memory.out, 0);
    }
  }
  {
    lanes_fixture<3> guest;
    guest.port.further(2).refuse_open = true;
    REQUIRE(guest.start_all() == ok);
    works_with(guest, 2, true);
    CHECK_EQ(guest.nic->lane_of(1), 1);
    CHECK(guest.nic->lane_of(2) != 2);
    CHECK_EQ(guest.nic->lane_of(3), 3);
  }
  lanes_fixture<3> guest; // withdrawn before the last is open: after its own, or before
  const auto as_ever = guest.port.further(2).on_open;
  for (const std::uint32_t gone : {1u, 3u}) {
    guest.port.further(2).on_open = [&guest, gone, open = as_ever](model::vmbus_host& host,
                                                                   model::host_channel& channel) {
      if (open)
        open(host, channel);
      guest.port.take_away(gone);
    };
    if (gone == 1)
      guest.join_all();
    REQUIRE(guest.start() == ok);
    CHECK_EQ(guest.nic->further_channels(), 2u);
    CHECK(guest.nic->lane_of(static_cast<std::uint16_t>(gone)) != gone);
    CHECK_EQ(sum(flows(guest)), 64u);
    CHECK_EQ(guest.stop(), ok);
    guest.settle();
  }
}

TEST_CASE("start: a filter that is refused, or not answered, ends the start and no more") {
  for (const bool answers : {true, false}) {
    lanes_fixture<2> guest;
    if (answers)
      guest.port.rndis_status[sets_filter] = 0xc0000001;
    else
      guest.port.mute_rndis = {sets_filter};
    CHECK_EQ(guest.start_all(),
             std::string(answers ? describe(netvsc_error::refused) : said(error::host_timeout)));
    CHECK(!guest.nic->running());
    guest.port.rndis_status.clear();
    guest.port.mute_rndis.clear();
    CHECK_EQ(guest.stop(), ok);
    guest.settle();
    REQUIRE(guest.start() == ok); // and it asks for channels again
    works_with(guest, 2, true);
  }
}

TEST_CASE("start: a channel withdrawn once the lanes are given ends the start") {
  for (const std::uint32_t question : {sets_parameters, sets_filter}) {
    lanes_fixture<2> guest;
    guest.port.late_rndis = {{question, time::milliseconds(50)}};
    guest.join_all();
    (void)guest.offered(vtr::hyperv::network_class);
    std::string started;
    guest.begin_start(started);
    guest.pass(time::milliseconds(20));
    CHECK(guest.lane(1).state() == lane_state::attached);
    CHECK_EQ(guest.lane(1).running(), question == sets_filter);
    guest.port.take_away(1);
    guest.pass(time::milliseconds(1));
    CHECK_EQ(started, said(error::channel_ended));
    CHECK_EQ(guest.stop(), ok);
    guest.settle();
    guest.port.late_rndis.clear();
    REQUIRE(guest.start() == ok);
    works_with(guest, 2, true);
  }
}

TEST_CASE("start: a frame that comes before a core has looked at its lane waits for it") {
  lanes_fixture<2> guest;
  guest.join_all();
  guest.cores[0].still = true;
  REQUIRE(guest.start() == ok);
  guest.arrive_on(1, numbered(5));
  guest.pass(time::seconds(3));
  CHECK(guest.lane(1).state() == lane_state::open);
  CHECK(!guest.lane(1).running());
  CHECK(guest.take(1).empty());
  guest.cores[0].still = false;
  guest.pass(time::milliseconds(1));
  CHECK(guest.lane(1).running());
  CHECK_EQ(guest.take(1).size(), 1u);
}

TEST_CASE("start: canceled at each of its waits, it leaves nothing behind") {
  lanes_fixture<3> guest;
  // Each answer about a channel takes the host some time, so that there is a wait to be cut.
  guest.port.channels_answered_after = time::microseconds(30);
  guest.port.late_rndis = {{asks_capabilities, time::microseconds(30)},
                           {sets_parameters, time::microseconds(30)}};
  guest.join_all();
  (void)guest.offered(vtr::hyperv::network_class);
  int canceled = 0;
  for (std::uint64_t after = 5; after < 300; after += 5) {
    io::cancel_source stop;
    std::string started;
    guest.begin_start(started, stop.token());
    guest.pass(time::microseconds(static_cast<std::int64_t>(after)));
    stop.request_cancel();
    guest.pass(time::milliseconds(1));
    canceled += started == "canceled" ? 1 : 0;
    CHECK(started == "canceled" || started == ok);
    CHECK_EQ(guest.stop(), ok);
    guest.settle();
    CHECK(guest.all_idle());
    guest.back = {};
    guest.pass(time::seconds(1)); // what the bus got comes back
    CHECK_EQ(guest.memory.out, 0);
  }
  CHECK(canceled >= 20 && canceled < 59); // some came to their end before
  REQUIRE(guest.start() == ok);
  works_with(guest, 3, true);
}

TEST_CASE("start: what makes no sense is refused before anything is asked") {
  lanes_fixture<2> guest;
  REQUIRE(guest.start_all() == ok);
  CHECK_EQ(guest.start(), said(error::channel_in_use));
  CHECK(guest.nic->running());
}
