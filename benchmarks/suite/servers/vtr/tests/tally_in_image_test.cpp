// tally_in_image.hpp on the cores of a made-up machine.
#include "../tally_in_image.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;

namespace {

// What a core has counted at this moment: 1 for the first, 10 for the second, 100 for the third,
// and 1000 more once five seconds have passed.
shop::counters counted_by(auto& net) {
  std::uint64_t mine = 1;
  for (std::size_t core = net.core().index(); core != 0; --core)
    mine *= 10;
  if (net.loop().now() >= time::instant{} + 5_s)
    mine += 1000;
  return {{mine, mine, mine, mine}, {mine, mine, mine, 2 * mine}, {}};
}

// The network of a core, which has done as much of everything as it has counted.
template <class Net>
struct working {
  Net& net;
  [[nodiscard]] auto& loop() noexcept { return net.loop(); }
  [[nodiscard]] auto core() noexcept { return net.core(); }
  [[nodiscard]] shop::core_work work() {
    const std::uint64_t mine = counted_by(net).postgres.open;
    return {mine, 2 * mine, 3 * mine, 4 * mine, 5 * mine, 6 * mine};
  }
  [[nodiscard]] std::uint64_t frames_between_cores() const noexcept { return 7; }
};
template <class Net>
working(Net&) -> working<Net>;

// Whether each core's work is there, at the place of its number, as it is at this time.
void check_work(auto& net, shop::tally& counting, shop::post_office& others) {
  alignas(16) std::array<std::byte, 1024> room;
  alloc::arena arena(room);
  const auto all = counting.work(others, arena);
  REQUIRE(all.has_value());
  CHECK_EQ(all->frames_between_cores, 7u);
  REQUIRE(all->cores.size() == net.core().count());
  std::uint64_t mine = 1;
  for (const shop::core_work& each : all->cores) {
    const std::uint64_t right = mine + (net.loop().now() >= time::instant{} + 5_s ? 1000 : 0);
    CHECK_EQ(each.connections, right);
    CHECK_EQ(each.passes, 2 * right);
    CHECK_EQ(each.sleeps, 3 * right);
    CHECK_EQ(each.interrupts, 4 * right);
    CHECK_EQ(each.frames_received, 5 * right);
    CHECK_EQ(each.frames_sent, 6 * right);
    mine *= 10;
  }
}

// Every core asks before and after the change; the last core answers only if it is told to.
task<void> all_ask(auto& net, shop::post_office& others, const bool& all_answer) {
  working with{net};
  shop::tally counting(with);
  co_await exec::with_scope(net.core().stop(), [&](exec::open_scope& scope) -> task<void> {
    const bool is_last = net.core().index() + 1 == net.core().count();
    if (all_answer || !is_last)
      scope.start(counting.answer(others, [&net] { return counted_by(net); }, net.core().stop()));
    for (const time::instant when : {time::instant{} + 1_s, time::instant{} + 6_s}) {
      (void)co_await net.loop().sleep_until(when);
      const time::instant asked = net.loop().now();
      bool answered = true;
      shop::counters sum{};
      try {
        sum = co_await counting.of_all(others, counted_by(net));
      } catch (const io_failure& late) {
        CHECK(late.is(errc::timed_out));
        answered = false;
      }
      const time::duration took = net.loop().now() - asked;
      // The last core knows its own; the others miss it.
      CHECK_EQ(answered, all_answer || is_last);
      if (answered) {
        const std::uint64_t right = when < time::instant{} + 5_s ? 111 : 3111;
        CHECK_EQ(sum.postgres.open, right);
        CHECK_EQ(sum.memcached.waited_ns, 2 * right);
        CHECK(took < 50_ms);
        if (all_answer)
          check_work(net, counting, others);
      } else {
        CHECK(took >= 1_s && took < 1100_ms);
      }
    }
    (void)co_await net.loop().sleep_until(time::instant{} + 8_s);
    net.core().end_all();
  });
}

void ask_on_three_cores(const bool all_answer) {
  net::testing::made_up_network net;
  net::testing::made_up_cores cores(net, 3);
  shop::post_office others;
  cores.run([](auto& on, auto& board, auto& all) { return all_ask(on, board, all); }, others,
            all_answer);
}

} // namespace

TEST_CASE("tally in an image: each core that asks hears the sum of all, as it is then") {
  ask_on_three_cores(true);
}
TEST_CASE("tally in an image: who misses an answer for a second hears no sum") {
  ask_on_three_cores(false);
}
TEST_CASE("tally in an image: one core asks nobody") {
  net::testing::made_up_network net;
  net::testing::made_up_cores cores(net, 1);
  shop::post_office others;
  cores.run(
      [](auto& on, auto& board) -> task<void> {
        working with{on};
        shop::tally counting(with);
        const time::instant asked = on.loop().now();
        const shop::counters sum = co_await counting.of_all(board, counted_by(on));
        CHECK_EQ(sum.postgres.open, 1u);
        check_work(on, counting, board);
        CHECK(on.loop().now() == asked);
      },
      others);
}
