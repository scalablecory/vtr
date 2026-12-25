// kept: a copy, or a mark, that the medium cannot read, as a disk answers for a sector that a cut
// has torn. The sweeps over cuts are in kept_power_test.cpp.
#include "fixture.hpp"

#include <array>
#include <coroutine>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace kept_tests;

namespace {

struct settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
};

// A disk on which each block can be made unreadable until it is written again.
struct bad_disk : disk {
  bad_disk() { dev.torn_blocks_fail(health); }
  void spoil(std::uint64_t block) { health[block] = block::block_health::unreadable; }
  [[nodiscard]] bool can_read_all() const {
    return std::ranges::all_of(
        health, [](block::block_health h) { return h == block::block_health::sound; });
  }
  // The block of the copy with the higher rank, or of the other one.
  [[nodiscard]] std::uint64_t newer() const {
    const auto rank = [&](std::uint64_t at) { return load_le64(bytes.data() + at * 512 + 16); };
    return rank(two) > rank(one) ? two : one;
  }
  [[nodiscard]] std::uint64_t older() const { return one + two - newer(); }
  // Saves 30 and then 31.
  void fill() {
    auto kept = place<settings>();
    CHECK(run(kept.claim()).kind == thrown::none);
    CHECK(run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(run(kept.save({.celsius = 31})).kind == thrown::none);
  }
  std::vector<block::block_health> health = std::vector<block::block_health>(56);
};
constexpr std::uint64_t to_mark = disk::one_mark - disk::one;

// A device whose reads fail with `how` from the `from`-th on, `many` of them.
struct failing_reads {
  [[nodiscard]] io::block_geometry geometry() const noexcept { return disk->geometry(); }
  template <class Read>
  struct reading {
    bool await_ready() { return read.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) { return read.await_suspend(caller); }
    auto await_resume() {
      auto done = read.await_resume();
      if (fails)
        done.status = std::unexpected(how);
      return done;
    }
    Read read;
    bool fails;
    io::error how;
  };
  auto read_blocks(std::uint64_t at, std::uint32_t blocks, lease into, io::cancel_token stop = {}) {
    using inner = decltype(disk->read_blocks(at, blocks, std::move(into), stop));
    const bool fails = reads >= from && reads - from < many;
    ++reads;
    return reading<inner>{disk->read_blocks(at, blocks, std::move(into), stop), fails, how};
  }
  auto write_blocks(std::uint64_t at, lease data, io::cancel_token stop = {},
                    io::block_write options = {}) {
    return disk->write_blocks(at, std::move(data), stop, options);
  }
  auto flush(io::cancel_token stop = {}) { return disk->flush(stop); }
  block::memory_device<>* disk;
  io::error how;
  unsigned from, many;
  unsigned reads = 0;
};

// A chip that cannot read the unit at `bad`.
struct bad_chip {
  [[nodiscard]] flash::geometry geometry() const noexcept { return part->geometry(); }
  task<io::completion<std::size_t>> read(std::uint64_t at, std::uint32_t bytes, lease into,
                                         io::cancel_token stop = {}) {
    if (fails && at >= bad && at < bad + chip::area)
      co_return io::completion<std::size_t>{std::unexpected(io::error::io_failure),
                                            std::move(into)};
    co_return co_await part->read(at, bytes, std::move(into), stop);
  }
  auto program(std::uint64_t at, lease data, io::cancel_token stop = {}) {
    return part->program(at, std::move(data), stop);
  }
  auto erase(std::uint64_t at, std::uint64_t bytes, io::cancel_token stop = {}) {
    return part->erase(at, bytes, stop);
  }
  flash::memory_device* part;
  std::uint64_t bad;
  bool fails = true;
};

} // namespace

TEST_CASE("kept: when the newer copy cannot be read, load() gives the older one and says so") {
  bad_disk d;
  d.fill();
  auto kept = d.place<settings>();
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 31);
  CHECK(!kept.may_be_older());
  d.spoil(d.newer());
  const auto found = d.run(kept.load());
  CHECK(found.kind == thrown::none);
  REQUIRE(found.value.has_value());
  CHECK_EQ(found.value->celsius, 30);
  CHECK(kept.may_be_older());

  // A save writes over what cannot be read, and not over the good copy, also the equal value.
  const std::uint64_t good = d.newer() == disk::one ? disk::two : disk::one;
  const auto block = static_cast<std::ptrdiff_t>(good * 512);
  const std::vector<std::byte> before(d.bytes.begin() + block, d.bytes.begin() + block + 512);
  CHECK(d.run(kept.save({.celsius = 30})).kind == thrown::none);
  CHECK(std::equal(before.begin(), before.end(), d.bytes.begin() + block));
  CHECK(d.can_read_all());
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 30);
  CHECK(!kept.may_be_older());
}

TEST_CASE("kept: when the older copy cannot be read, load() gives the newer one and no alarm") {
  bad_disk d;
  d.fill();
  d.spoil(d.older());
  auto kept = d.place<settings>();
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 31);
  CHECK(!kept.may_be_older()); // the mark behind it is of an earlier save
  CHECK(d.run(kept.save({.celsius = 32})).kind == thrown::none);
  CHECK(d.can_read_all());
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 32);
}

TEST_CASE("kept: a finished save whose bytes went bad is told from a cut, also with its mark") {
  for (const int state : {0, 1, 2}) {
    bad_disk d;
    d.fill();
    const std::uint64_t newer = d.newer();
    if (state == 0) // the bytes are read, and are not what was written
      d.bytes[newer * 512 + 64] ^= std::byte{1};
    else // the copy, and its mark with it or older than it, as before a save that was cut
      d.spoil(newer);
    if (state == 1)
      d.spoil(newer + to_mark);
    else if (state == 2)
      std::ranges::fill(std::span(d.bytes).subspan((newer + to_mark) * 512, 512), std::byte{0});
    auto kept = d.place<settings>();
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, 30);
    CHECK_EQ(kept.may_be_older(), state != 2);
  }
}

TEST_CASE("kept: a new copy ranks above the mark of the one that was lost in its place") {
  bad_disk d;
  d.fill();
  const std::uint64_t bad = d.newer();
  const auto rank_in = [&](std::uint64_t block) {
    return load_le64(d.bytes.data() + block * 512 + 16);
  };
  const std::uint64_t lost = rank_in(bad + to_mark);
  d.spoil(bad);
  auto kept = d.place<settings>();
  // The value that was lost: with the lost rank too, the old mark would be this copy's.
  CHECK(d.run(kept.save({.celsius = 31})).kind == thrown::none);
  CHECK(rank_in(bad) > lost);
  CHECK_EQ(rank_in(bad), rank_in(bad + to_mark));

  // The same for claim().
  d.spoil(bad);
  const std::uint64_t again = rank_in(bad + to_mark);
  CHECK(d.run(kept.claim()).kind == thrown::none);
  CHECK(rank_in(bad) > again);
}

TEST_CASE("kept: a mark that nothing can follow does not stop the saves") {
  bad_disk d;
  d.fill();
  const std::uint64_t bad = d.newer();
  kept::detail::write_mark(std::span(d.bytes).subspan((bad + to_mark) * 512, 512),
                           {.check = 1, .rank = kept::detail::highest_rank});
  d.spoil(bad);
  auto kept = d.place<settings>();
  for (const int celsius : {32, 33, 34}) {
    CHECK(d.run(kept.save({.celsius = celsius})).kind == thrown::none);
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, celsius);
    CHECK(!kept.may_be_older());
  }
}

TEST_CASE("kept: the object that saved writes again when the other copy went bad meanwhile") {
  bad_disk d;
  auto kept = d.place<settings>();
  CHECK(d.run(kept.claim()).kind == thrown::none);
  CHECK(d.run(kept.save({.celsius = 30})).kind == thrown::none);
  d.spoil(d.older());
  CHECK(d.run(kept.save({.celsius = 30})).kind == thrown::none);
  CHECK(d.can_read_all());
  const auto writes = d.changes();
  CHECK(d.run(kept.save({.celsius = 30})).kind == thrown::none); // and then nothing
  CHECK_EQ(d.changes(), writes);
}

TEST_CASE("kept: a save that cannot write over the bad copy fails, and the good one stands") {
  bad_disk d;
  d.fill();
  const std::uint64_t bad = d.newer();
  d.spoil(bad);
  d.dev.fail_writes(bad, 1);
  auto kept = d.place<settings>();
  CHECK(d.run(kept.save({.celsius = 32})).kind == thrown::io_failure);
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 30);
  CHECK(kept.may_be_older());
}

TEST_CASE("kept: with nothing whole beside a copy that cannot be read, only claim() goes on") {
  // Both copies, one alone, and one beside a stranger's bytes: what is there is not known.
  for (const int state : {0, 1, 2, 3}) {
    bad_disk d;
    if (state != 1)
      d.fill();
    d.spoil(d.newer());
    if (state == 0)
      d.spoil(d.older());
    else if (state >= 2)
      std::ranges::fill(std::span(d.bytes).subspan(d.older() * 512, 512),
                        state == 2 ? std::byte{0x5a} : std::byte{0});
    const auto before = d.all();
    auto kept = d.place<settings>();
    CHECK(d.run(kept.load()).kind == thrown::io_failure);
    CHECK(d.run(kept.save({.celsius = 1})).kind == thrown::io_failure);
    CHECK_EQ(d.changes(), state == 1 ? 0u : 8u); // claim() and two saves
    CHECK(d.all() == before);
    CHECK(d.run(kept.claim()).kind == thrown::none);
    CHECK(d.can_read_all());
    const auto found = d.run(kept.load());
    CHECK(found.kind == thrown::none);
    CHECK(!found.value.has_value());
    CHECK(d.run(kept.save({.celsius = 1})).kind == thrown::none);
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, 1);
  }
}

TEST_CASE("kept: a mark that cannot be read is a missing one: the next copy goes over its own") {
  for (const bool readable : {true, false}) {
    bad_disk d;
    d.fill();
    const std::uint64_t newer = d.newer(), older = d.older();
    if (readable)
      std::ranges::fill(std::span(d.bytes).subspan((newer + to_mark) * 512, 512), std::byte{0});
    else
      d.spoil(newer + to_mark);
    auto kept = d.place<settings>();
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, 31);
    CHECK(!kept.may_be_older()); // both copies are there
    CHECK(d.run(kept.save({.celsius = 32})).kind == thrown::none);
    CHECK_EQ(d.newer(), newer);
    CHECK(d.can_read_all());
    d.spoil(newer);
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, 30); // the one of `older` was left alone
    CHECK_EQ(d.older(), older);
  }
}

TEST_CASE("kept: the only whole copy is never written over, with its mark or without") {
  // A save saw this copy's mark in the disk's cache, began to write over the other one, and a
  // cut then took both that copy and the mark.
  for (const bool readable : {true, false}) {
    bad_disk d;
    d.fill();
    const std::uint64_t only = d.newer(), torn = d.older();
    std::ranges::fill(std::span(d.bytes).subspan((only + to_mark) * 512, 512), std::byte{0});
    if (readable)
      std::ranges::fill(std::span(d.bytes).subspan(torn * 512 + 40, 100), std::byte{0x77});
    else
      d.spoil(torn);
    d.dev.fail_writes(torn, 1);
    auto kept = d.place<settings>();
    CHECK(d.run(kept.save({.celsius = 32})).kind == thrown::io_failure); // it tried the other one
    CHECK_EQ(d.run(kept.load_or({})).value.celsius, 31);
    CHECK(!kept.may_be_older());
  }
}

TEST_CASE("kept: an area's older mark does not count for the copy that went over its own") {
  bad_disk d;
  d.fill();
  const std::uint64_t newer = d.newer();
  // A save that wrote its copy and no mark: the copy before it had one, which is still there.
  const auto mark = static_cast<std::ptrdiff_t>((newer + to_mark) * 512);
  const std::vector<std::byte> old_mark(d.bytes.begin() + mark, d.bytes.begin() + mark + 512);
  auto kept = d.place<settings>();
  CHECK(d.run(kept.save({.celsius = 32})).kind == thrown::none);
  CHECK(d.run(kept.save({.celsius = 33})).kind == thrown::none);
  CHECK_EQ(d.newer(), newer);
  std::ranges::copy(old_mark, d.bytes.begin() + mark);
  auto again = d.place<settings>();
  CHECK(d.run(again.save({.celsius = 34})).kind == thrown::none);
  CHECK_EQ(d.newer(), newer); // over the one that has no mark of its own
}

TEST_CASE("kept: in flash a copy that cannot be read leaves the other one, and is always said") {
  // Two saves, of 30 and of 31, are in the first unit and in the second.
  for (const std::uint64_t unit : {1u, 2u}) {
    chip c;
    bad_chip part{.part = &c.dev, .bad = unit * chip::area};
    auto kept = kept::value<settings>(part, {.name = "test", .at = 1});
    part.fails = false;
    CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(c.run(kept.save({.celsius = 31})).kind == thrown::none);
    part.fails = true;
    CHECK_EQ(c.run(kept.load_or({})).value.celsius, unit == 1 ? 31 : 30);
    CHECK(kept.may_be_older());
    part.fails = false;
    CHECK_EQ(c.run(kept.load_or({})).value.celsius, 31);
    CHECK(!kept.may_be_older());
  }
}

TEST_CASE("kept: in flash a finished save whose bytes went bad is said, whichever of them it was") {
  // The value of the largest size too, whose last marks are at the end of the unit.
  const auto sweep = []<class T>(T first, T second, std::uint32_t program_unit) {
    chip c(program_unit);
    {
      auto kept = c.place<T>();
      CHECK(c.run(kept.save(first)).kind == thrown::none);
      CHECK(c.run(kept.save(second)).kind == thrown::none);
    }
    const std::vector<std::byte> good = c.bytes;
    // The name of the format, its number, the checksum, the size, the rank, our name, the value.
    for (const std::size_t at : {0u, 7u, 8u, 12u, 14u, 16u, 32u, 64u, 71u}) {
      for (const std::size_t area : {std::size_t{0}, chip::area}) { // the older one, the newer one
        c.bytes[chip::first + area + at] ^= std::byte{0x10};
        auto kept = c.place<T>();
        const auto found = c.run(kept.load());
        CHECK(found.kind == thrown::none);
        REQUIRE(found.value.has_value());
        CHECK(std::ranges::equal(std::as_bytes(std::span(&*found.value, 1)),
                                 std::as_bytes(std::span(area == 0 ? &second : &first, 1))));
        CHECK_EQ(kept.may_be_older(), area != 0);
        // A save cures it.
        if (area != 0) {
          CHECK(c.run(kept.save(second)).kind == thrown::none);
          CHECK(c.run(kept.load()).kind == thrown::none);
          CHECK(!kept.may_be_older());
        }
        std::ranges::copy(good, c.bytes.begin());
      }
    }
  };
  using large = std::array<std::uint32_t, 432>;
  large one{}, two{};
  one.fill(30);
  two.fill(31);
  for (const std::uint32_t program_unit : {1u, 16u, 256u}) {
    sweep(settings{.celsius = 30}, settings{.celsius = 31}, program_unit);
    sweep(one, two, program_unit);
  }
}

TEST_CASE("kept: in flash the only value that was ever saved is said to be lost, too") {
  chip c;
  auto kept = c.place<settings>();
  CHECK(!c.run(kept.load()).value.has_value());
  CHECK(!kept.may_be_older()); // a new chip
  CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
  CHECK_EQ(c.run(kept.load_or({})).value.celsius, 30);
  CHECK(!kept.may_be_older()); // the other unit is as it was made
  c.bytes[chip::first + 64] ^= std::byte{1};
  const auto found = c.run(kept.load());
  CHECK(found.kind == thrown::none);
  CHECK(!found.value.has_value());
  CHECK(kept.may_be_older());
}

TEST_CASE("kept: one failed read is tried again, and then nothing was lost") {
  for (unsigned from = 0; from < 3; ++from) {
    bad_disk d;
    d.fill();
    failing_reads part{.disk = &d.dev, .how = io::error::io_failure, .from = from, .many = 1};
    auto kept = kept::value<settings>(part, {.at = disk::one, .name = "test"});
    const auto found = d.run(kept.load_or({}));
    if (from == 2) { // the value itself, after both copies were looked at
      CHECK(found.kind == thrown::io_failure);
      continue;
    }
    CHECK_EQ(found.value.celsius, 31);
    CHECK(!kept.may_be_older());
  }
}

TEST_CASE("kept: a device that goes away gives a failure and never an old value") {
  for (const io::error how : {io::error::io_failure, io::error::not_connected, io::error::timed_out,
                              io::error::canceled, io::error::closed})
    for (unsigned from = 0; from < 4; ++from) {
      bad_disk d;
      d.fill();
      failing_reads part{.disk = &d.dev, .how = how, .from = from, .many = ~0u};
      auto kept = kept::value<settings>(part, {.at = disk::one, .name = "test"});
      const auto found = d.run(kept.load());
      if (from == 3) // it stayed long enough
        CHECK_EQ(found.value->celsius, 31);
      else
        CHECK(found.kind != thrown::none);
    }
}

TEST_CASE("kept: only a failure of the medium counts as a copy that cannot be read") {
  for (const io::error how :
       {io::error::not_connected, io::error::timed_out, io::error::canceled, io::error::closed})
    for (unsigned from = 0; from < 3; ++from) {
      bad_disk d;
      d.fill();
      // As long as the tries at one copy last: then it is back.
      failing_reads part{.disk = &d.dev, .how = how, .from = from, .many = 2};
      auto kept = kept::value<settings>(part, {.at = disk::one, .name = "test"});
      CHECK(d.run(kept.load()).kind != thrown::none);
      const auto writes = d.changes();
      part.reads = 0;
      if (from < 2) {
        CHECK(d.run(kept.save({.celsius = 32})).kind != thrown::none);
        CHECK_EQ(d.changes(), writes);
      }
    }
}
