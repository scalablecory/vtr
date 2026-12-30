// net::run_on_every_core of a machine without an operating system: how core 0 and the others share
// a network card that has less room than they have to send (vtr/net_config/detail/card_shares.hpp
// and core_card.hpp). The card here sends one frame after the other, each for a time of its own, so
// that at a short pass of core 0's loop one place comes free at a time, and at a long one many.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <span>
#include <utility>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/detail/card_shares.hpp>
#include <vtr/net_config/detail/core_card.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::detail::card_shares;
using net::detail::crew;

namespace {

// What left the card of one side.
struct side {
  std::size_t frames = 0;
  time::duration longest_gap{}; // without one
  time::instant last{};
  void sent(time::instant at) {
    ++frames;
    longest_gap = std::max(longest_gap, at - last);
    last = at;
  }
};

// A card with `room` places, of which it tells `promised`.
struct cable_board {
  std::size_t promised = 256;
  time::duration on_cable = 12_us; // a frame: 1 gigabit a second
  std::size_t mixes = 1;           // it is done with any of so many first
  std::size_t room = 256;
  std::size_t batch = 1;   // it tells of so many sent ones at once, or when it has none left
  std::size_t untold = 0;  // sent, and not told
  std::deque<bool> ring{}; // whether each is core 0's own
  time::instant now{1'000'000}, sending_since = now;
  side own{}, others{};
  std::uint32_t dice = 1;

  void until(time::instant then) {
    now = then;
    while (!ring.empty() && now - sending_since >= on_cable) {
      sending_since = sending_since + on_cable;
      dice = dice * 1'664'525 + 1'013'904'223;
      const auto which =
          ring.begin() + static_cast<std::ptrdiff_t>((dice >> 16) % std::min(mixes, ring.size()));
      (*which ? own : others).sent(sending_since);
      ring.erase(which);
      untold = ring.empty() || untold + 1 == batch ? 0 : untold + 1;
    }
    if (ring.empty())
      sending_since = now;
  }

  struct card {
    cable_board* of;
    io::outcome<void> try_transmit(lease frame) {
      if (of->ring.size() + of->untold == of->room)
        return std::unexpected(io::error::no_buffer_space);
      of->ring.push_back(frame.size() == 100);
      return {};
    }
    [[nodiscard]] std::size_t tx_places() const noexcept { return of->promised; }
    [[nodiscard]] std::size_t tx_in_flight() const noexcept { return of->ring.size() + of->untold; }
    [[nodiscard]] io::mac_address mac() const noexcept { return {}; }
    [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
  };
  card make_card(buffer_pool&) noexcept { return {this}; }
};

enum class sends : std::uint8_t { tcp, datagrams };

struct shared_card {
  std::size_t cores;
  crew all;
  cable_board board;
  paged_buffer_pool<> frames{2048};
  net::detail::core_card<cable_board::card> card;
  // Of the stack's TCP: when it tries again, and how long it waits (stack::retry_blocked_output).
  time::instant tcp_at = time::instant::max();
  time::duration tcp_waits = net::detail::tx_retry_delay;

  explicit shared_card(std::size_t of, cable_board on = {})
      : cores(of), all(of, 4, {1, 2}, nullptr, [](void*, std::size_t) noexcept {}),
        board(std::move(on)), card((all.settle(of, {}), all), board, frames) {
    board.own.last = board.others.last = board.now;
  }
  bool own_sends() {
    lease frame = frames.try_acquire();
    frame.clear();
    (void)frame.append(100);
    return card.try_transmit(std::move(frame)).has_value();
  }
  // A connection that always has more: it sends until it is refused, and waits twice as long after
  // each further refusal.
  void tcp() {
    if (tcp_at != time::instant::max()) {
      if (board.now < tcp_at)
        return;
      tcp_waits = std::min(tcp_waits * 2, net::detail::tx_retry_max_delay);
    }
    while (own_sends()) {
    }
    tcp_at = board.now + tcp_waits;
  }
  // One pass of core 0's loop, before which the others had all the time to fill their rings.
  void pass(time::duration every, sends what, bool others = true) {
    static constexpr std::array<std::byte, 60> bytes{};
    for (std::size_t core = 1; others && core < cores; ++core)
      while (all.send(core, bytes, 0) && core + 1 == cores) { // one each, and the last the rest
      }
    (void)card.send_out(frames, true, board.now, [this]() noexcept { // stack::retry_output
      if (tcp_at == time::instant::max())
        return;
      tcp_at = board.now;
      tcp_waits = net::detail::tx_retry_delay / 2;
    });
    if (what == sends::tcp)
      tcp();
    else
      for (std::int64_t i = 0; i <= every.ns / board.on_cable.ns; ++i)
        (void)own_sends();
    board.until(board.now + every);
  }
};

} // namespace

namespace {
// Both sides always have more than the card takes, for `span`: neither has less than half of what
// would be its equal part, nor is without a frame on the cable for longer than `gap`, and the card
// is not idle. A pass of core 0's loop takes any of `passes`.
void runs_fairly(std::size_t cores, const cable_board& on, sends what,
                 std::span<const time::duration> passes, time::duration span,
                 time::duration gap = 2_ms) {
  shared_card it(cores, on);
  std::uint32_t dice = 3;
  const time::instant end = it.board.now + span;
  while (it.board.now < end) {
    dice = dice * 1'664'525 + 1'013'904'223;
    it.pass(passes[(dice >> 16) % passes.size()], what);
  }
  const side &own = it.board.own, &others = it.board.others;
  const auto without = [&](const side& one) {
    return std::max(one.longest_gap, it.board.now - one.last);
  };
  const std::size_t sum = own.frames + others.frames,
                    all = static_cast<std::size_t>(span.ns / on.on_cable.ns);
  const bool fair = own.frames * cores * 2 >= sum &&
                    others.frames * cores * 2 >= sum * (cores - 1) && without(own) <= gap &&
                    without(others) <= gap && sum * 100 >= all * 95;
  CHECK(fair);
  if (!fair)
    std::printf("%zu cores, %zu places told, %s, %zu passes from %lld us: %zu and %zu of %zu, "
                "without one for %lld and %lld us\n",
                cores, on.promised, what == sends::tcp ? "tcp" : "datagrams", passes.size(),
                static_cast<long long>(passes[0].ns / 1000), own.frames, others.frames, all,
                static_cast<long long>(without(own).ns / 1000),
                static_cast<long long>(without(others).ns / 1000));
}
} // namespace

TEST_CASE("every core: neither the first core nor the others starve at a full card, however long "
          "a pass takes") {
  for (const std::size_t cores : {std::size_t{2}, std::size_t{4}, std::size_t{8}})
    for (const std::size_t promised : {std::size_t{256}, std::size_t{180}}) // it has 256
      for (const sends what : {sends::tcp, sends::datagrams})
        for (const time::duration every : {2_us, 12_us, 13_us, 15_us, 25_us, 100_us, 1_ms})
          runs_fairly(cores, {.promised = promised}, what, {&every, 1}, 300_ms);
}

TEST_CASE(
    "every core: neither starves while short and long passes take turns, or the card tells of "
    "many sent frames at once") {
  // A full card has work for 3 ms, so nobody can be sure of less.
  static constexpr std::array around_100{50_us, 100_us, 150_us, 200_us};
  static constexpr std::array any{2_us, 13_us, 100_us, 250_us, 1_ms};
  for (const std::size_t cores : {std::size_t{2}, std::size_t{4}, std::size_t{8}})
    for (const sends what : {sends::tcp, sends::datagrams})
      for (const std::size_t batch : {std::size_t{1}, std::size_t{64}}) {
        runs_fairly(cores, {.batch = batch}, what, around_100, 1_s, 4_ms);
        runs_fairly(cores, {.batch = batch}, what, any, 1_s, 4_ms);
      }
}

TEST_CASE("every core: neither starves at a card with more places than are counted") {
  for (const std::size_t places : {card_shares::most, card_shares::most + 1, std::size_t{6000}})
    for (const std::size_t cores : {std::size_t{2}, std::size_t{4}, std::size_t{8}})
      for (const sends what : {sends::tcp, sends::datagrams})
        for (const time::duration every : {13_us, 100_us, 250_us})
          runs_fairly(cores, {.promised = places, .on_cable = 1200_ns, .room = places}, what,
                      {&every, 1}, 100_ms, 5_ms); // a full card has work for 4.9 ms
}

TEST_CASE("every core: neither starves at a card that sends all it has in a third of a "
          "millisecond") {
  for (const std::size_t cores : {std::size_t{2}, std::size_t{4}, std::size_t{8}})
    for (const sends what : {sends::tcp, sends::datagrams})
      for (const time::duration every : {2_us, 5_us, 15_us})
        runs_fairly(cores, {.on_cable = 1200_ns}, what, {&every, 1}, 30_ms);
}

TEST_CASE("every core: neither starves at a card that is done with its frames in no order") {
  for (const std::size_t cores : {std::size_t{2}, std::size_t{4}, std::size_t{8}})
    for (const sends what : {sends::tcp, sends::datagrams})
      for (const time::duration every : {2_us, 13_us, 100_us})
        runs_fairly(cores, {.mixes = 16}, what, {&every, 1}, 300_ms);
}

TEST_CASE("every core: the first core has only its places while others wait, though the card has "
          "more than it told") {
  shared_card it(4, {.promised = 8});
  it.pass(1_us, sends::datagrams);
  for (int i = 0; i < 20; ++i)
    (void)it.own_sends();
  CHECK_EQ(std::ranges::count(it.board.ring, true), 2);
  CHECK_EQ(std::ranges::count(it.board.ring, false), 6);
}

TEST_CASE("every core: a card's places are divided by the number of cores, and each side has one") {
  CHECK_EQ(card_shares::of_others(256, 4), 192u);
  CHECK_EQ(card_shares::of_others(256, 2), 128u);
  CHECK_EQ(card_shares::of_others(255, 8), 224u);
  CHECK_EQ(card_shares::of_others(4, 8), 3u);
  CHECK_EQ(card_shares::of_others(2, 8), 1u);
  CHECK_EQ(card_shares::of_others(1, 8), 1u); // which they can only have in turn
  CHECK_EQ(card_shares::of_others(0, 8), 1u);
}

TEST_CASE("every core: whose the frames in a card are is known after any number of them") {
  card_shares it;
  std::deque<bool> model;
  std::uint32_t dice = 7;
  std::size_t fullest = 0;
  for (int i = 0; i < 200'000; ++i) {
    dice = dice * 1'664'525 + 1'013'904'223;
    const bool of_other = (dice >> 20 & 3) != 0;
    if (!it.full()) {
      it.took(of_other);
      model.push_back(of_other);
    }
    fullest = std::max(fullest, model.size());
    if ((dice >> 8) % 6000 == 0) {
      const std::size_t left = (dice >> 16) % (model.size() + 1);
      while (model.size() > left)
        model.pop_front();
      it.has(left);
      CHECK_EQ(it.others(), static_cast<std::size_t>(std::ranges::count(model, true)));
      CHECK_EQ(it.own() + it.others(), model.size());
    }
  }
  CHECK_EQ(fullest, card_shares::most);
}
