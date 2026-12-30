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
  struct card {
    small_board* of;
    io::outcome<void> try_transmit(lease frame) {
      if (of->room == 0)
        return std::unexpected(io::error::no_buffer_space);
      --of->room;
      of->sizes.push_back(frame.size());
      return {};
    }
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
  // What the TCP of core 0's stack does with `left` frames in a turn: after a refusal it waits, and
  // twice as long after each further one (stack::retry_blocked_output).
  void tcp_sends(std::size_t& left) {
    if (tcp_waits_until != time::instant::max()) {
      if (now < tcp_waits_until)
        return;
      tcp_waits = std::min(tcp_waits * 2, net::detail::tx_retry_max_delay);
    }
    tcp_waits_until = time::instant::max();
    while (left != 0) {
      if (!sends()) {
        tcp_waits_until = now + tcp_waits;
        return;
      }
      --left;
    }
    tcp_waits = net::detail::tx_retry_delay;
  }
  time::instant tcp_waits_until = time::instant::max();
  time::duration tcp_waits = net::detail::tx_retry_delay;
  bool other_sends(std::size_t core, std::size_t size = 60, std::uint32_t network = 0) {
    static constexpr std::array<std::byte, own_size> bytes{};
    return all.send(core, std::span(bytes).first(size), network);
  }
  bool turn(bool cable = true) { return turn(cable, frames); }
  bool turn(bool cable, buffer_pool& from) {
    return card.send_out(from, cable, now, [this] { // stack::retry_output
      if (tcp_waits_until == time::instant::max())
        return;
      tcp_waits_until = now;
      tcp_waits = net::detail::tx_retry_delay / 2;
    });
  }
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

TEST_CASE("every core: after each frame of the first core go as many of the others as there are") {
  first_core it(4, plenty);
  (void)it.turn();
  for (std::size_t i = 0; i < 7; ++i) // while the first core is in one long turn
    REQUIRE(it.other_sends(1, 60 + i));
  CHECK(it.sends());
  CHECK(it.sends());
  CHECK(it.board.sizes == std::vector<std::size_t>{100, 60, 61, 62, 100, 63, 64, 65});
  it.board.sizes.clear();
  it.board.room = 1; // for its own; the last one waits, and is tried again at the next turn
  CHECK(it.sends());
  CHECK(it.card.next_deadline() <= it.now);
  it.board.room = plenty;
  (void)it.turn();
  CHECK(it.board.sizes == std::vector<std::size_t>{100, 66});
  CHECK_EQ(it.all.counts().lost, 0u);
}

TEST_CASE("every core: the last place of the card is the first core's, and what it refuses then "
          "is not lost") {
  first_core it(4, 1);
  (void)it.turn();
  for (std::size_t core = 1; core < 4; ++core)
    REQUIRE(it.other_sends(core));
  CHECK(it.sends());
  CHECK(!it.sends()); // full, and no frame of the others is tried in its place
  it.board.room = plenty;
  CHECK(it.sends());
  CHECK_EQ(it.board.own(), 2u);
  CHECK_EQ(it.board.sizes.size(), 5u);
  CHECK_EQ(it.all.counts().lost, 0u);
}

TEST_CASE("every core: the first core gets its part of a card that is always full") {
  for (const time::duration pass : {100_us, 700_us, 3_ms}) {
    first_core it(4, 0);
    std::size_t left = 1'000, passes = 0;
    while (left != 0 && ++passes < 1'000) {
      it.board.room = 64; // the card sends on, while the others have more than it takes
      for (std::size_t i = 0; i < 100; ++i)
        (void)it.other_sends(1 + i % 3);
      (void)it.turn();
      it.tcp_sends(left);
      it.now = it.now + pass;
    }
    CHECK_EQ(left, 0u);
    const std::size_t own = it.board.own(), others = it.board.sizes.size() - own;
    CHECK_EQ(own, 1'000u);
    CHECK(others > 2 * own); // three cores
    CHECK(others < 5 * own);
  }
}

TEST_CASE("every core: the others stand back for the first core for two milliseconds, and then "
          "have a turn") {
  first_core it(4, 0);
  (void)it.turn();
  for (std::size_t i = 0; i < 100; ++i)
    REQUIRE(it.other_sends(1));
  CHECK(!it.sends()); // and it never tries again
  it.board.room = 200;
  CHECK(!it.turn());
  CHECK(it.card.may_sleep()); // until then
  it.card.awake();
  CHECK(it.card.next_deadline() == it.now + 2_ms);
  it.now = it.now + 2_ms;
  it.board.room = 0;
  CHECK(!it.sends()); // the second refusal gives it no second pause
  it.board.room = 200;
  CHECK(it.turn());
  CHECK_EQ(it.board.sizes.size(), 64u);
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
