// A card taken out of its slot while it is in use, and what is there when the driver looks
// for it again: the same card, which goes on, or another one, an unreadable one or none,
// which ends the use of the card until init(). Each case runs over both card classes. A FAT
// volume over an exchanged card is in sd_volume_test.cpp.
#include "fixture.hpp"

#include <vector>
#include <vtr/block/read_write.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sim/search.hpp>

using namespace vtr;
using namespace vtr::sd::tests;

namespace {

using plain = card_fixture<sd::card<sd::testing::sim_host, exec::executor>>;
using fast = card_fixture<sd::high_speed_card<sd::testing::sim_host, exec::executor>>;

constexpr std::uint8_t others_byte = 0xee; // what every byte of the second card holds

template <class Fixture>
bool others_bytes_untouched(Fixture& f) {
  for (std::uint64_t lba = 0; lba < f.sc.o_.blocks; ++lba)
    for (const std::byte b : f.sc.block(lba))
      if (b != std::byte{others_byte})
        return false;
  return true;
}

// Another card in the slot, powered up: other bytes, and a CID that differs in one bit.
template <class Fixture>
void put_in_another(Fixture& f) {
  f.sc.o_.serial ^= 1;
  for (std::uint64_t lba = 0; lba < f.sc.o_.blocks; ++lba)
    f.fill(lba, others_byte);
  f.sc.power_cycle();
}

// The first request after a card was put in unseen: the card is idle, does not take the
// command and answers nothing. That one command is the only one it does not take.
template <class Fixture>
void first_after_a_reset(Fixture& f) {
  const auto first = f.write(1, 1, 3);
  REQUIRE(!first.status);
  CHECK(first.status.error() == io::error::timed_out);
  CHECK_EQ(f.sc.violations.size(), 1u);
  f.sc.violations.clear();
}

template <class Fixture>
struct flusher {
  static task<void> into(Fixture& f, io::result<void>& out) {
    last_thrown = thrown::none;
    try {
      out = co_await f.card.flush();
    } catch (const vtr::failure& e) {
      out = std::unexpected(e.code());
      last_thrown = io::testing::kind_of(e);
    }
  }
};
template <class Fixture>
io::result<void> flush(Fixture& f) {
  io::result<void> out{};
  REQUIRE(f.run(flusher<Fixture>::into(f, out)));
  return out;
}

// Every request is refused with the exchange's own error, and sends the card nothing.
template <class Fixture>
void check_ended(Fixture& f) {
  CHECK(f.card.exchanged());
  CHECK(!f.card.ready());
  const unsigned sent = f.sc.commands;
  for (int i = 0; i < 2; ++i) {
    const auto wrote = f.write(1, 1, 7);
    REQUIRE(!wrote.status);
    CHECK(wrote.status.error() == io::error::not_found);
    CHECK(last_thrown == thrown::io_failure);
    const auto got = f.read(1);
    REQUIRE(!got.status);
    CHECK(got.status.error() == io::error::not_found);
    const auto flushed = flush(f);
    REQUIRE(!flushed);
    CHECK(flushed.error() == io::error::not_found);
    CHECK(last_thrown == thrown::io_failure);
  }
  CHECK_EQ(f.sc.commands, sent);
  CHECK_EQ(f.buffers_free(), buf_count);
  CHECK_EQ(f.card.stats().exchanged, 1u);
  CHECK_EQ(f.card.stats().reidentified, 0u);
  CHECK_EQ(f.card.medium_finds(), 1u); // init()'s: the other card was refused
}

// init() takes whatever card is there, and its requests run.
template <class Fixture>
void check_opened_anew(Fixture& f) {
  REQUIRE(f.init().has_value());
  CHECK(f.card.ready());
  CHECK(!f.card.exchanged());
  CHECK(f.write(1, 1, 7).status.has_value());
  CHECK(f.sc.block(1)[0] == std::byte{7});
}

template <class Fixture>
void exchanged_while_idle(bool detected) {
  Fixture f;
  REQUIRE(f.up);
  REQUIRE(f.write(1, 1, 3).status.has_value());
  if (detected) {
    f.host.present = false;
    CHECK(!f.write(1, 1, 3).status);
    f.host.present = true;
  }
  put_in_another(f);
  if (!detected)
    first_after_a_reset(f);
  const auto next = f.write(1, 1, 3);
  REQUIRE(!next.status);
  CHECK(next.status.error() == io::error::not_found);
  check_ended(f);
  CHECK(others_bytes_untouched(f));
  check_opened_anew(f);
}

// The card is taken out once it has taken 3 blocks of an 8-block write.
template <class Fixture>
void taken_out_within_a_write(bool another) {
  Fixture f;
  REQUIRE(f.up);
  f.expect_violations = true; // the host has the next block on its way to a card that is idle
  bool out = false;
  const unsigned before = f.sc.blocks_written;
  f.each_pass = [&] {
    if (!out && f.sc.blocks_written == before + 3) {
      out = true;
      if (another)
        put_in_another(f);
      else
        f.sc.power_cycle();
    }
  };
  CHECK(!f.write(8, 8, 5).status);
  REQUIRE(out);
  f.each_pass = nullptr;
  const auto again = f.write(8, 8, 5);
  if (another) {
    REQUIRE(!again.status);
    CHECK(again.status.error() == io::error::not_found);
    check_ended(f);
    CHECK(others_bytes_untouched(f));
    check_opened_anew(f);
  } else {
    CHECK(again.status.has_value());
    CHECK(f.sc.block(15)[511] == std::byte{5});
    CHECK_EQ(f.card.stats().reidentified, 1u);
    CHECK_EQ(f.card.stats().exchanged, 0u);
    CHECK_EQ(f.card.medium_finds(), 2u);
  }
}

template <class Fixture>
void unreadable_cid() {
  Fixture f;
  REQUIRE(f.up);
  f.sc.power_cycle();
  first_after_a_reset(f);
  f.sc.no_answer.insert(sd::cmd::all_send_cid);
  const auto next = f.read(1);
  REQUIRE(!next.status);
  CHECK(next.status.error() == io::error::not_found);
  f.sc.no_answer.clear();
  check_ended(f);
  check_opened_anew(f);
}

template <class Fixture>
void nothing_in_the_slot(bool detected) {
  Fixture f;
  REQUIRE(f.up);
  (detected ? f.host.present : f.sc.removed) = !detected;
  const auto first = f.read(1);
  REQUIRE(!first.status);
  CHECK(first.status.error() == (detected ? io::error::not_connected : io::error::timed_out));
  CHECK(!f.card.exchanged()); // it may be back when it is looked for
  const auto next = f.read(1);
  REQUIRE(!next.status);
  CHECK(next.status.error() == io::error::not_found);
  f.host.present = true;
  f.sc.removed = false;
  f.sc.power_cycle();
  check_ended(f); // the same card, but it was away when it was looked for
  check_opened_anew(f);
}

// No card, and a controller that reports no error for that: every response and block is 0.
template <class Fixture>
void nothing_reported() {
  enum class what : std::uint8_t { one_block, blocks, write, flush };
  for (const what first : {what::one_block, what::blocks, what::write, what::flush}) {
    Fixture f;
    REQUIRE(f.up);
    f.sc.removed = f.sc.empty_reads_zero = true;
    io::result<void> r{};
    if (first == what::flush)
      r = flush(f);
    else if (const auto c =
                 first == what::write ? f.write(1, 1, 3) : f.read(1, first == what::blocks ? 4 : 1);
             !c.status)
      r = std::unexpected(c.status.error());
    REQUIRE(!r);
    // A written block needs a CRC status from the card: none came.
    CHECK(r.error() == (first == what::write ? io::error::timed_out : io::error::io_failure));
    CHECK(!f.card.exchanged()); // it may be back when it is looked for
    const auto next = f.read(1);
    REQUIRE(!next.status);
    CHECK(next.status.error() == io::error::not_found);
    check_ended(f);
    CHECK(!f.init().has_value());
    f.sc.removed = false;
    f.sc.power_cycle();
    check_opened_anew(f);
  }
}

template <class Fixture>
void canceled_while_identified_again() {
  Fixture f;
  REQUIRE(f.up);
  f.sc.power_cycle();
  first_after_a_reset(f);
  io::cancel_source stop;
  const std::size_t before = f.count(sd::cmd::send_if_cond);
  f.each_pass = [&] {
    if (f.count(sd::cmd::send_if_cond) != before)
      stop.request_cancel();
  };
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(Fixture::read_into(f.card, 1, 1, f.buffer(), stop.token(), out)));
  f.each_pass = nullptr;
  REQUIRE(!out.status);
  CHECK(out.status.error() == io::error::canceled);
  CHECK(!f.card.exchanged());
  CHECK(f.read(1).status.has_value());
}

template <class Fixture>
void failure_after_the_cid() {
  Fixture f;
  REQUIRE(f.up);
  f.sc.power_cycle();
  first_after_a_reset(f);
  f.sc.no_answer.insert(sd::cmd::send_csd);
  const auto next = f.read(1);
  REQUIRE(!next.status);
  CHECK(next.status.error() == io::error::timed_out);
  CHECK(!f.card.exchanged());
  f.sc.no_answer.clear();
  CHECK_EQ(f.card.medium_finds(), 1u); // a card that did not answer is not found
  CHECK(f.read(1).status.has_value());
  CHECK_EQ(f.card.stats().reidentified, 1u);
  CHECK_EQ(f.card.medium_finds(), 2u);
}

constexpr int pages = 10, page_blocks = 8;

// Saves ten pages, one after another. One that fails is saved again, a tenth of a second
// later, until the card is another one.
template <class Card>
task<void> save_pages(sim::test_bench& bench, Card& card, int& saved) {
  std::vector<std::byte> page(page_blocks * 512);
  while (saved < pages && !card.exchanged()) {
    bool ok = false;
    std::ranges::fill(page, std::byte(saved + 1));
    try {
      if (!card.ready())
        (void)co_await card.init({});
      if (card.ready()) {
        co_await block::write(card, static_cast<std::uint64_t>(page_blocks * saved), page);
        ok = true;
      }
    } catch (const vtr::failure& e) {
      bench.note("page {} is not saved: {}", saved, e.what());
    }
    if (ok)
      bench.note("page {} is saved", saved++);
    else
      co_await bench.loop.sleep_for(time::milliseconds(100));
  }
}

// The card leaves the slot after some block, and it or another one is put in.
template <class Card>
void taken_out_at_any_block(sim::test_bench& bench) {
  sd::testing::sim_card in_slot;
  sd::testing::sim_host slot(in_slot);
  Card card(slot, bench.loop);
  const unsigned at = static_cast<unsigned>(bench.dice().below(pages * page_blocks));
  const bool another = bench.dice().chance(0.5);
  const std::uint64_t last = in_slot.o_.blocks - 1; // that nobody writes
  bench.when([&] { return in_slot.blocks_written >= at && card.ready(); },
             another ? "another card is put in" : "the card is taken out and put back",
             [&] {
               if (another) {
                 in_slot.o_.serial ^= 1;
                 for (std::uint64_t lba = 0; lba <= last; ++lba)
                   std::ranges::fill(in_slot.block(lba), std::byte{others_byte});
               }
               in_slot.power_cycle();
             });
  int saved = 0;
  bench.run(save_pages(bench, card, saved), slot);
  const bool theirs = in_slot.block(last)[0] == std::byte{others_byte};
  bench.must(saved == pages || theirs, "all pages are saved, or the card is another one: {}",
             saved);
  for (int i = 0; i < pages * page_blocks; ++i) {
    const std::byte want = theirs ? std::byte{others_byte} : std::byte(i / page_blocks + 1);
    const auto block = in_slot.block(static_cast<std::uint64_t>(i));
    bench.must(std::ranges::count(block, want) == 512,
               "the card has what was saved, and another card what it had: block {} of page {} "
               "ends in {}, not {}",
               i % page_blocks, i / page_blocks, block[511], want);
  }
}

} // namespace

TEST_CASE("sd exchange: a card that leaves at any block of a file loses nothing that was saved") {
  CHECK(sim::search(500, taken_out_at_any_block<sd::card<sd::testing::sim_host, exec::executor>>));
  CHECK(sim::search(
      500, taken_out_at_any_block<sd::high_speed_card<sd::testing::sim_host, exec::executor>>));
}

TEST_CASE("sd exchange: another card put in while idle is not written, and ends the use") {
  for (bool detected : {false, true}) {
    exchanged_while_idle<plain>(detected);
    exchanged_while_idle<fast>(detected);
  }
}

TEST_CASE("sd exchange: another card put in within a multi-block write is not written") {
  taken_out_within_a_write<plain>(true);
  taken_out_within_a_write<fast>(true);
}

TEST_CASE("sd exchange: the same card reset within a multi-block write takes it again") {
  taken_out_within_a_write<plain>(false);
  taken_out_within_a_write<fast>(false);
}

TEST_CASE("sd exchange: a card whose CID cannot be read is another card") {
  unreadable_cid<plain>();
  unreadable_cid<fast>();
}

TEST_CASE("sd exchange: no card where it is looked for ends the use, also if it comes back") {
  for (bool detected : {false, true}) {
    nothing_in_the_slot<plain>(detected);
    nothing_in_the_slot<fast>(detected);
  }
}

TEST_CASE("sd exchange: an empty slot that answers with zeros and no error fails every request") {
  nothing_reported<plain>();
  nothing_reported<fast>();
}

TEST_CASE("sd exchange: a card taken out before the switch, with no error reported, fails init") {
  fast f({}, false);
  constexpr std::uint8_t bus_width_set = sd::cmd::set_bus_width + 100;
  f.each_pass = [&] {
    if (f.count(bus_width_set) == 1)
      f.sc.removed = f.sc.empty_reads_zero = true;
  };
  CHECK(!f.init().has_value());
  CHECK_EQ(f.count(sd::cmd::switch_func), 1u);
}

TEST_CASE("sd exchange: a request canceled while the card is identified leaves it to the next") {
  canceled_while_identified_again<plain>();
  canceled_while_identified_again<fast>();
}

TEST_CASE("sd exchange: the same card that fails after its CID is tried again") {
  failure_after_the_cid<plain>();
  failure_after_the_cid<fast>();
}

TEST_CASE("sd exchange: another card put in while the first is raised again is not written") {
  fast f;
  REQUIRE(f.up);
  f.expect_violations = true; // the new card is sent the next CMD6 while it is idle
  f.sc.power_cycle();
  CHECK(!f.write(1, 1, 3).status);
  const std::size_t before = f.count(sd::cmd::switch_func);
  bool out = false;
  f.each_pass = [&] {
    if (!out && f.count(sd::cmd::switch_func) == before + 1) {
      out = true;
      put_in_another(f);
    }
  };
  const auto next = f.write(1, 1, 3);
  f.each_pass = nullptr;
  REQUIRE(out);
  REQUIRE(!next.status);
  CHECK(next.status.error() == io::error::not_found);
  check_ended(f);
  CHECK(others_bytes_untouched(f));
  check_opened_anew(f);
}
