// net::watched_board (vtr/net_config/watched_board.hpp): how much each core of a machine computes.
#include <array>
#include <cstddef>
#include <vtr/coro/task.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/net_config/watched_board.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

using watched_cores = net::watched_board<net::testing::office_cores>;
static_assert(net::many_core_board<watched_cores>);
using watched_one = net::watched_board<net::testing::office_board>;
static_assert(net::board<watched_one> && !net::many_core_board<watched_one>);

// The office's clock goes on, and no core sleeps meanwhile.
void compute(net::testing::office& office, time::duration how_long) {
  const time::instant until = office.network.w.now() + how_long;
  while (office.network.w.now() < until)
    office.network.w.wait(until);
}

struct scene {
  using shared_by_threads = void; // the cores take turns here
  net::testing::office office;
  watched_cores board{office, 3};
  std::array<exec::core_use, 3> seen{};
};

// The first core computes for 500 ms at 5 s, the second one for 300 ms at 10 s, and the third one
// for 100 ms at 12 s, and then looks at all of them.
task<void> all_compute(auto& net, scene& at) {
  const std::array when = {5_s, 10_s, 12_s};
  const std::array how_long = {500_ms, 300_ms, 100_ms};
  const std::size_t core = net.core().index();
  (void)co_await net.loop().sleep_until(time::instant{} + when[core]);
  compute(at.office, how_long[core]);
  if (core == 2)
    for (std::size_t i = 0; i < at.seen.size(); ++i)
      at.seen[i] = at.board.watches()[i].at(net.loop().now());
}

task<void> one_computes(auto& net, net::testing::office& office) {
  (void)co_await net.loop().sleep_for(4_s);
  compute(office, 200_ms);
  (void)co_await net.loop().sleep_for(1_s);
}

} // namespace

TEST_CASE("watched board: each core is told apart, from another one") {
  scene at;
  auto& [office, board, seen] = at;
  net::run_on_every_core(
      board, {.hostname = "shop"}, [](auto& net, scene& all) { return all_compute(net, all); }, at);
  // The office's clock goes on in the first core's sleep alone. While another one computes then,
  // the first one is awake and waits for its turn, or still asleep, as the order of the turns is.
  CHECK(seen[0].busy >= 500_ms && seen[0].busy <= 900_ms);
  CHECK_EQ(seen[1].busy.ns, (300_ms).ns);
  CHECK_EQ(seen[2].busy.ns, (100_ms).ns);
  for (const exec::core_use& core : seen)
    CHECK_EQ(core.elapsed.ns, (12'100_ms).ns);

  // The other cores are at rest once the program has ended; this one goes on.
  REQUIRE(board.watches().size() == 3);
  const time::duration before = board.use_of(0).busy;
  compute(office, 5_s);
  CHECK_EQ((board.use_of(0).busy - before).ns, (5_s).ns);
  CHECK_EQ(board.use_of(1).busy.ns, (300_ms).ns);
  CHECK_EQ(board.use_of(2).busy.ns, (100_ms).ns);
  const auto [panicked, text] = testing::panics_with([&] { (void)board.use_of(3); });
  CHECK(panicked && text.contains("core < watches().size()"));
}

TEST_CASE("watched board: of a machine with one core") {
  net::testing::office office;
  watched_one board(office);
  net::machine net(board, {.hostname = "fridge"});
  net::run(net, [&office](auto& on) { return one_computes(on, office); });
  CHECK_EQ(board.use_of(0).busy.ns, (200_ms).ns);
  CHECK_EQ(board.use_of(0).elapsed.ns, office.network.w.now().ns);
}
