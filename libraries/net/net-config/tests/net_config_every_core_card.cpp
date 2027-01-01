// net::run_on_every_core of a machine without an operating system: the way of the other cores'
// frames over core 0 to the card (vtr/net_config/detail/core_card.hpp), with a card that has few
// places and frees them when the test says so. And which parts of long datagrams keep a place
// (detail/received_frame.hpp).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net_config/detail/core_card.hpp>
#include <vtr/net_config/detail/received_frame.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::detail::crew;

namespace {

constexpr std::size_t own_size = 100; // of core 0's frames; the others' are shorter

// A card with room for so many frames until it is given more.
struct small_board {
  std::size_t room = 0;
  std::vector<std::size_t> sizes{}; // of what it took
  std::size_t places = 100'000;     // with `room` of them free
  std::size_t asked = 0;            // how often it was given one
  struct card {
    small_board* of;
    io::outcome<void> try_transmit(lease frame) {
      ++of->asked;
      if (of->room == 0)
        return std::unexpected(io::error::no_buffer_space);
      --of->room;
      of->sizes.push_back(frame.size());
      return {};
    }
    [[nodiscard]] std::size_t tx_places() const noexcept { return of->places; }
    [[nodiscard]] std::size_t tx_in_flight() const noexcept { return of->places - of->room; }
    [[nodiscard]] io::mac_address mac() const noexcept { return {}; }
    [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
  };
  card make_card(buffer_pool&) noexcept { return {this}; }
  [[nodiscard]] std::size_t own() const {
    return static_cast<std::size_t>(std::ranges::count(sizes, own_size));
  }
};
constexpr std::size_t plenty = 100'000;

struct first_core {
  crew all;
  small_board board;
  paged_buffer_pool<> frames{2048};
  net::detail::core_card<small_board::card> card;
  time::instant now{1'000'000};

  explicit first_core(std::size_t cores, std::size_t room)
      : all(cores, 4, {1, 2}, nullptr, [](void*, std::size_t) noexcept {}), board{.room = room},
        card((all.settle(cores, {}), all), board, frames) {}
  // One of its own: whether the card took it.
  bool sends() {
    lease frame = frames.try_acquire();
    frame.clear();
    (void)frame.append(own_size);
    return card.try_transmit(std::move(frame)).has_value();
  }
  bool other_sends(std::size_t core, std::size_t size = 60, std::uint32_t network = 0) {
    static constexpr std::array<std::byte, own_size> bytes{};
    return all.send(core, std::span(bytes).first(size), network);
  }
  bool turn(bool cable = true) { return turn(cable, frames); }
  bool turn(bool cable, buffer_pool& from) {
    return card.send_out(from, cable, now, [this]() noexcept { ++tries; });
  }
  int tries = 0; // how often core 0's stack was told to send again
};

} // namespace

TEST_CASE("every core: the first core sleeps while the card takes nothing, and then sends all") {
  first_core it(2, 0);
  for (int i = 0; i < 3; ++i)
    REQUIRE(it.other_sends(1));
  CHECK(!it.card.may_sleep()); // there is something to do
  (void)it.turn();
  CHECK(it.card.may_sleep());
  it.card.awake();
  CHECK(it.card.next_deadline() == it.now + 1_ms);
  (void)it.turn();
  CHECK_EQ(it.board.asked, 1u); // not at each turn
  it.now = it.now + 1_ms;
  CHECK(!it.turn()); // it looks again, and again a millisecond later
  CHECK(it.card.may_sleep());
  it.card.awake();
  CHECK(it.card.next_deadline() == it.now + 1_ms);
  it.board.room = plenty;
  it.now = it.now + 1_ms;
  CHECK(it.turn());
  CHECK_EQ(it.board.sizes.size(), 3u);
  CHECK(it.card.next_deadline() == time::instant::max());
}

TEST_CASE("every core: before each frame of the first core go as many of the others as there are") {
  first_core it(4, plenty);
  (void)it.turn();
  for (std::size_t i = 0; i < 7; ++i) // while the first core is in one long turn
    REQUIRE(it.other_sends(1, 60 + i));
  CHECK(it.sends());
  CHECK(it.sends());
  CHECK(it.board.sizes == std::vector<std::size_t>{60, 61, 62, 100, 63, 64, 65, 100});
  it.board.sizes.clear();
  it.board.room = 1; // which is the others', who have hardly any
  CHECK(!it.sends());
  CHECK(it.board.sizes == std::vector<std::size_t>{66});
  CHECK_EQ(it.all.counts().lost, 0u);
}

TEST_CASE("every core: the first core's room is what it gets, with the others' frames before it") {
  first_core it(4, plenty);
  (void)it.turn();
  for (std::size_t i = 0; i < 7; ++i)
    REQUIRE(it.other_sends(1, 60 + i));
  CHECK(it.card.has_room(2));
  CHECK(it.board.sizes == std::vector<std::size_t>{60, 61, 62});
  CHECK(it.sends()); // both of the answer, and none between them that could take their place
  CHECK(it.sends());
  CHECK(it.sends());
  CHECK(it.board.sizes == std::vector<std::size_t>{60, 61, 62, 100, 100, 63, 64, 65, 100});

  first_core alone(4, 8); // while the others send nothing, all places are its own
  alone.board.places = 8;
  CHECK(alone.card.has_room(8));
  CHECK(!alone.card.has_room(9));
  for (int i = 0; i < 8; ++i)
    REQUIRE(alone.sends());
  CHECK(!alone.card.has_room(1));
  CHECK(!alone.sends());
}

TEST_CASE("every core: room that the first core asked for and left unused ends with its turn") {
  first_core it(4, plenty);
  (void)it.turn();
  CHECK(it.card.has_room(20)); // and it sends none of them
  (void)it.turn();
  for (std::size_t i = 0; i < 7; ++i)
    REQUIRE(it.other_sends(1, 60 + i));
  CHECK(it.sends());
  CHECK(it.board.sizes == std::vector<std::size_t>{60, 61, 62, 100}); // theirs go first again
}

TEST_CASE("every core: the first core has no room in the others' places while they wait") {
  first_core it(4, 8);
  it.board.places = 8;
  for (std::size_t i = 0; i < 20; ++i)
    REQUIRE(it.other_sends(1 + i % 3));
  (void)it.turn(); // six
  CHECK(it.card.has_room(2));
  CHECK(!it.card.has_room(3));
  CHECK(it.sends());
  CHECK(it.card.has_room(1));
  CHECK(it.sends());
  CHECK(!it.card.has_room(1));
  CHECK(!it.sends());
  it.board.places = 0; // it doesn't run: the send says what is wrong
  it.board.room = 0;
  CHECK(it.card.has_room(1));

  // They wait for a buffer, and the card is empty.
  first_core scarce(4, 8);
  scarce.board.places = 8;
  REQUIRE(scarce.other_sends(1));
  fixed_buffer_pool<2048, 1> one;
  const lease held = one.try_acquire();
  (void)scarce.turn(true, one);
  CHECK(scarce.card.has_room(2));
  CHECK(!scarce.card.has_room(3));
}

TEST_CASE("every core: another core's room is that of its way to the first") {
  for (const bool wide : {false, true}) {
    first_core it(2, plenty);
    net::detail::core_card<small_board::card> other(it.all, 1);
    if (wide)
      it.all.widen(1);
    std::size_t fitted = 0;
    for (; other.has_room(1) && fitted < plenty; ++fitted)
      REQUIRE(it.other_sends(1));
    CHECK(!it.other_sends(1));
    CHECK(fitted >= 2);
    if (wide)
      CHECK_EQ(fitted, net::detail::crew_wide);
    it.card.awake();
    (void)it.turn(); // at most 64 of them
    const std::size_t left = it.board.sizes.size();
    CHECK(left != 0);
    CHECK(other.has_room(left));
    CHECK(!other.has_room(left + 1));
  }
}

TEST_CASE("every core: the others leave the first core its places, and it leaves them theirs") {
  first_core it(4, 8);
  it.board.places = 8;
  for (std::size_t i = 0; i < 20; ++i)
    REQUIRE(it.other_sends(1 + i % 3));
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), 6u);
  it.now = it.now + 1_s; // however long the first core does not come
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), 6u);
  CHECK(it.card.may_sleep());
  it.card.awake();
  CHECK(it.sends());
  CHECK(it.sends());
  CHECK_EQ(it.board.own(), 2u);
  CHECK(!it.sends()); // full
  it.board.room = 1;  // one of the others' has left, and they take its place
  CHECK(!it.sends());
  CHECK_EQ(it.board.sizes.size(), 9u);
  CHECK_EQ(it.board.own(), 2u);
  it.board.room = 7; // all have left but the last, one of the others'
  CHECK(it.sends());
  CHECK(it.sends());
  CHECK_EQ(it.board.sizes.size(), 16u); // 5 more of theirs, at most three before each
  CHECK_EQ(it.all.counts().lost, 0u);
}

TEST_CASE("every core: the first core has all places while the others send nothing") {
  first_core it(4, 8);
  it.board.places = 8;
  (void)it.turn();
  for (int i = 0; i < 8; ++i)
    CHECK(it.sends());
  REQUIRE(it.other_sends(1));
  REQUIRE(it.other_sends(2));
  it.board.room = 1; // the next places are the others'
  CHECK(!it.sends());
  it.board.room = 1;
  CHECK(!it.sends());
  it.board.room = 1; // nobody waits any more
  CHECK(it.sends());
  CHECK_EQ(it.board.own(), 9u);
}

TEST_CASE("every core: a frame for a cable that is out does not wait for a place") {
  first_core it(4, 8);
  it.board.places = 8;
  for (std::size_t i = 0; i < 20; ++i)
    REQUIRE(it.other_sends(1));
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), 6u);
  (void)it.turn(false);
  CHECK_EQ(it.board.sizes.size(), 6u);
  CHECK(it.all.nothing_out()); // lost, as on a cable
}

TEST_CASE("every core: the last frame of the others, which the card refused, is still to be sent") {
  first_core it(4, 4);
  it.board.places = 4;
  (void)it.turn();
  while (it.sends()) { // all places, while nobody waits
  }
  CHECK(!it.card.has_to_send());
  REQUIRE(it.other_sends(1));
  (void)it.turn();
  CHECK(it.all.nothing_out()); // it has left its ring
  CHECK(it.card.has_to_send());
  it.board.room = 1;
  it.now = it.now + 1_ms;
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), 5u);
  CHECK(!it.card.has_to_send());
}

TEST_CASE("every core: a card has no more frames than are counted") {
  first_core it(4, plenty);
  (void)it.turn();
  std::size_t own = 0;
  while (own < plenty && it.sends())
    ++own;
  CHECK_EQ(own, net::detail::card_shares::most);
  REQUIRE(it.other_sends(1));
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), own);
  it.board.room = plenty;
  it.now = it.now + 1_ms;
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), own + 1);
  CHECK(it.sends());
}

TEST_CASE("every core: a stack whose frame was refused is told to try again each millisecond") {
  first_core it(4, 0);
  (void)it.turn();
  CHECK_EQ(it.tries, 0);
  CHECK(!it.sends());
  (void)it.turn();
  CHECK_EQ(it.tries, 1);
  CHECK(it.card.next_deadline() == time::instant::max());
  CHECK(!it.sends());
  (void)it.turn();
  CHECK_EQ(it.tries, 1);
  CHECK(it.card.may_sleep());
  it.card.awake();
  CHECK(it.card.next_deadline() == it.now + 1_ms);
  it.now = it.now + 1_ms;
  (void)it.turn();
  CHECK_EQ(it.tries, 2);
}

TEST_CASE("every core: without a free buffer the others' frames wait, and none is lost") {
  first_core it(2, plenty);
  for (std::size_t i = 0; i < 50; ++i)
    REQUIRE(it.other_sends(1, 40 + i));
  fixed_buffer_pool<2048, 1> one;
  lease held = one.try_acquire(); // all there are
  REQUIRE(!held.empty());
  CHECK(!it.turn(true, one));
  CHECK(it.card.may_sleep());
  it.card.awake();
  CHECK(it.card.next_deadline() == it.now + 1_ms);
  CHECK(it.board.sizes.empty());
  CHECK_EQ(it.all.counts().no_buffer, 1u);
  held = {};
  it.now = it.now + 1_ms;
  CHECK(it.turn(true, one)); // the card gives each back at once
  std::vector<std::size_t> in_order;
  for (std::size_t i = 0; i < 50; ++i)
    in_order.push_back(40 + i);
  CHECK(it.board.sizes == in_order);
  CHECK_EQ(it.all.counts().lost, 0u);
  CHECK_EQ(it.all.counts().no_buffer, 1u);
}

TEST_CASE("every core: without a free buffer the frames for a core wait, and none is lost") {
  first_core it(2, plenty);
  net::testing::sim_network office(1);
  net::stack& mine = office.add_host(1).net;
  net::detail::core_card<small_board::card> other(it.all, 1);
  it.all.open(1, true);
  const std::array<std::byte, 60> frame{};
  for (std::size_t i = 0; i < 100; ++i) // more than it takes in a turn
    REQUIRE(it.all.pass(1, frame, net::detail::passed_frame::to_that_core, false, true));
  fixed_buffer_pool<2048, 1> one;
  lease held = one.try_acquire(); // all there are
  REQUIRE(!held.empty());
  (void)other.has_news();
  CHECK(!other.take(mine, one, it.now));
  CHECK_EQ(mine.stats().rx_frames, 0u);
  CHECK(other.may_sleep()); // and does not turn round and round meanwhile
  other.awake();
  CHECK(other.next_deadline() == it.now + 1_ms);
  held = {};
  it.now = it.now + 1_ms;
  CHECK(!other.take(mine, one, it.now - 1_us));
  CHECK(other.take(mine, one, it.now)); // the stack gives each back at once
  CHECK_EQ(mine.stats().rx_frames, 64u);
  CHECK(!other.may_sleep());
  CHECK(other.next_deadline() == time::instant::max());
  CHECK(other.take(mine, one, it.now));
  CHECK_EQ(mine.stats().rx_frames, 100u);
  CHECK(other.may_sleep());
  other.awake();
  CHECK(!other.take(mine, one, it.now));
  CHECK_EQ(it.all.counts().lost, 0u);
  CHECK_EQ(it.all.counts().no_buffer, 1u);
}

TEST_CASE("every core: a frame that was written for another network does not go out in this one") {
  first_core it(2, plenty);
  net::detail::network_news now;
  now.network = 2;
  it.card.enters(now);
  for (const std::uint32_t network : {1u, 2u, 1u})
    REQUIRE(it.other_sends(1, 60, network));
  (void)it.turn();
  CHECK_EQ(it.board.sizes.size(), 1u);
}

TEST_CASE("every core: a frame for a cable that is out does not go out when it is in again") {
  first_core it(2, plenty);
  REQUIRE(it.other_sends(1, 60));
  CHECK(it.turn(false));
  REQUIRE(it.other_sends(1, 61));
  CHECK(it.turn(true));
  CHECK(it.board.sizes == std::vector<std::size_t>{61});
}

TEST_CASE("every core: a core with a wide ring has it for itself, and each gets its turn") {
  first_core it(4, plenty);
  it.all.widen(1);
  it.all.widen(1); // a second port
  for (std::size_t i = 0; i < net::detail::crew_wide; ++i)
    REQUIRE(it.other_sends(1, 61));
  CHECK(!it.other_sends(1, 61));
  REQUIRE(it.other_sends(2, 62)); // over the ring that all have
  it.all.widen(3);
  REQUIRE(it.other_sends(3, 63));
  CHECK_EQ(it.all.counts().unsent, 1u);
  CHECK(!it.card.may_sleep());
  (void)it.turn();
  std::ranges::sort(it.board.sizes.begin(), it.board.sizes.begin() + 3);
  CHECK(std::ranges::equal(std::span(it.board.sizes).first(5),
                           std::array<std::size_t, 5>{61, 62, 63, 61, 61}));
}

TEST_CASE("every core: datagrams in parts to a port of all cores cost others one place") {
  net::detail::datagram_ways ways;
  const auto name = [](std::uint32_t id) { return net::detail::datagram_name{{}, {}, id}; };
  const time::instant now{1'000'000};
  for (std::uint32_t id = 1; id <= 16; ++id)
    ways.goes_to(name(id), 2, now + time::milliseconds(id));
  for (std::uint32_t id = 100; id < 200; ++id)
    ways.goes_to(name(id), crew::each_has_it, now + 1_s);
  CHECK(!ways.core_of(name(1), now + 1_s)); // the oldest
  for (std::uint32_t id = 2; id <= 16; ++id)
    CHECK(ways.core_of(name(id), now + 1_s) == std::optional<std::size_t>(2));
  ways.goes_to(name(20), 3, now + 2_s);
  CHECK(ways.core_of(name(2), now + 2_s).has_value());
  CHECK(!ways.core_of(name(199), now + 2_s)); // the one whose parts are lost made room
}
