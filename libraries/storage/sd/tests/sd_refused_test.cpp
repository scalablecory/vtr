// How many coroutine frames a card's transfer takes.
#include "fixture.hpp"

#include <vtr/allocators/pool.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/sd/high_speed.hpp>

using namespace vtr;

namespace {

using plain = sd::card<sd::testing::sim_host, exec::executor>;
using fast = sd::high_speed_card<sd::testing::sim_host, exec::executor>;

enum class what : std::uint8_t { read, write, flush };

// The blocks that the default pool has given so far, frames all of them while a card works.
std::uint64_t frames_given() {
  const alloc::pool_stats now = alloc::default_pool::stats();
  return now.allocations + now.large;
}

template <class Card>
task<void> work_on(sd::tests::card_fixture<Card>& f, what op, std::uint64_t& frames) {
  const auto before = frames_given();
  if (op == what::read) {
    const auto got = co_await f.card.read_blocks(3, 4, f.buffer());
    CHECK(got.status.has_value());
  } else if (op == what::write) {
    lease data = f.buffer();
    std::memset(data.append(2048).data(), 0x5a, 2048);
    const auto got = co_await f.card.write_blocks(3, std::move(data));
    CHECK(got.status.has_value());
  } else {
    co_await f.card.flush();
  }
  frames = frames_given() - before;
}

template <class Card>
void transfers_take_one_frame() {
  sd::tests::card_fixture<Card> f;
  REQUIRE(f.up);
  for (const what op : {what::read, what::write, what::flush}) {
    std::uint64_t frames = 0;
    REQUIRE(f.run(work_on(f, op, frames)));
    if (vtr::testing::elides_awaited_frames)
      CHECK_EQ(frames, 1u);
    else
      CHECK(frames > 1u);
  }
}

} // namespace

TEST_CASE("sd refused: a transfer takes one frame where the compiler elides") {
  transfers_take_one_frame<plain>();
  transfers_take_one_frame<fast>();
}
