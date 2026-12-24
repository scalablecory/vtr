// What a coroutine frame that is refused does to a card: a lost card's search and
// identification take a frame of their own. Each request is run again and again with the default
// pool emptied one turn of the loop later, so that every frame taken on the way is refused once;
// afterwards the card has to work as before. Also how many frames a transfer takes.
#include "fixture.hpp"

#include <optional>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/sd/high_speed.hpp>

using namespace vtr;

namespace {

using plain = sd::card<sd::testing::sim_host, exec::executor>;
using fast = sd::high_speed_card<sd::testing::sim_host, exec::executor>;

enum class what : std::uint8_t { init, read, write, flush };
struct ended {
  sd::tests::thrown kind = sd::tests::thrown::none;
  std::uint64_t frames = 0; // the operation took
};

// `work`, awaited in the pool as it is, or already emptied (`empty`: once the operation has its
// first frame).
template <class Op>
task<void> settle(std::optional<refused_frames::emptied_pool>* empty, Op work, ended& out) {
  if (empty != nullptr)
    empty->emplace();
  try {
    (void)co_await std::move(work);
  } catch (const vtr::failure& e) {
    out.kind = io::testing::kind_of(e);
  }
}
template <class Card>
task<void> work_on(sd::tests::card_fixture<Card>& f, what op,
                   std::optional<refused_frames::emptied_pool>* empty, ended& out) {
  const auto before = refused_frames::frames_given();
  if (op == what::init) {
    co_await settle(empty, f.card.init({}), out);
  } else if (op == what::read) {
    co_await settle(empty, f.card.read_blocks(3, 4, f.buffer()), out);
  } else if (op == what::write) {
    lease data = f.buffer();
    std::memset(data.append(2048).data(), 0x5a, 2048);
    co_await settle(empty, f.card.write_blocks(3, std::move(data)), out);
  } else {
    co_await settle(empty, f.card.flush(), out);
  }
  out.frames = refused_frames::frames_given() - before;
}

// `op` with its frames refused from each turn on, on a card that is there, or that was pulled and
// put back. Whatever ends, the next request works. How many ended for the want of a frame.
template <class Card>
int refused_at_each_turn(what op, bool lost) {
  int refused = 0;
  for (int at = -1; at < 1000; ++at) {
    sd::tests::card_fixture<Card> f;
    REQUIRE(f.up);
    REQUIRE(f.write(3, 4, 0x5a).status.has_value());
    if (lost) {
      f.host.present = false;
      CHECK(!f.read(1).status);
      f.host.present = true;
      f.sc.power_cycle();
    }
    std::optional<refused_frames::emptied_pool> empty;
    int turn = 0;
    f.each_pass = [&] {
      if (turn++ == at)
        empty.emplace();
    };
    ended r;
    REQUIRE(f.run(work_on(f, op, at < 0 ? &empty : nullptr, r)));
    f.each_pass = nullptr;
    empty.reset();
    refused += r.kind == sd::tests::thrown::out_of_space;
    CHECK(r.kind == sd::tests::thrown::out_of_space || r.kind == sd::tests::thrown::none);
    CHECK_EQ(f.buffers_free(), sd::tests::buf_count);
    if (op == what::init && r.kind != sd::tests::thrown::none)
      REQUIRE(f.init().has_value());
    // A command that a refused frame kept from ending fails the next request at most.
    if (!f.read(3, 4).status)
      CHECK(refused != 0 && !vtr::testing::elides_awaited_frames);
    const auto back = f.read(3, 4);
    REQUIRE(back.status.has_value());
    CHECK(back.buffer.bytes()[2047] == std::byte{0x5a});
    CHECK_EQ(f.card.stats().refused_busy, 0u);
    if (turn <= at)
      return refused;
  }
  CHECK(false); // it never ended before the pool was emptied
  return refused;
}

template <class Card>
void transfers_take_one_frame() {
  sd::tests::card_fixture<Card> f;
  REQUIRE(f.up);
  for (const what op : {what::read, what::write, what::flush}) {
    ended r;
    REQUIRE(f.run(work_on(f, op, nullptr, r)));
    CHECK(r.kind == sd::tests::thrown::none);
    if (vtr::testing::elides_awaited_frames)
      CHECK_EQ(r.frames, 1u);
    else
      CHECK(r.frames > 1u);
  }
}

template <class Card>
void usable_after_a_refusal() {
  for (const what op : {what::read, what::write, what::flush}) {
    CHECK_EQ(refused_at_each_turn<Card>(op, false) == 0, vtr::testing::elides_awaited_frames);
    CHECK(refused_at_each_turn<Card>(op, true) > 0);
  }
  CHECK_EQ(refused_at_each_turn<Card>(what::init, false) == 0, vtr::testing::elides_awaited_frames);
}

} // namespace

TEST_CASE("sd refused: a transfer takes one frame where the compiler elides") {
  transfers_take_one_frame<plain>();
  transfers_take_one_frame<fast>();
}

TEST_CASE("sd refused: a request that is refused a frame leaves the card usable") {
  usable_after_a_refusal<plain>();
  usable_after_a_refusal<fast>();
}
