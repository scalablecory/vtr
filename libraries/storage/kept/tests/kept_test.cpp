// kept: whose a place is, what each call refuses, and what it leaves alone. What survives a
// power cut is in kept_power_test.cpp, and the bytes are in kept_format_test.cpp.
#include "fixture.hpp"

#include <array>
#include <cstring>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace kept_tests;

namespace {

struct settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
  friend bool operator==(const settings&, const settings&) = default;
};
// The same settings in the next version of the program.
struct new_settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
  std::uint32_t night_to = 6;
};

template <std::size_t N>
struct block_of {
  std::array<std::uint8_t, N> bytes{};
};
template <std::size_t N>
block_of<N> pattern(unsigned seed) {
  block_of<N> made;
  for (std::size_t i = 0; i < N; ++i)
    made.bytes[i] = static_cast<std::uint8_t>(i * 7 + i / 256 + seed);
  return made;
}

struct with_float {
  float ratio = 0.5f;
  std::uint32_t count = 0;
};
struct with_hole {
  std::uint8_t mode = 0;
  std::uint32_t count = 0;
};
struct with_tail {
  std::uint32_t count = 0;
  std::uint8_t mode = 0;
};
struct hole_named {
  std::uint8_t mode = 0;
  std::uint8_t spare[3] = {};
  std::uint32_t count = 0;
};

// A part that did not program once, and says that it did, or that it did not.
struct liar {
  [[nodiscard]] flash::geometry geometry() const noexcept { return part->geometry(); }
  auto read(std::uint64_t at, std::uint32_t bytes, lease into, io::cancel_token stop = {}) {
    return part->read(at, bytes, std::move(into), stop);
  }
  task<io::completion<std::size_t>> program(std::uint64_t at, lease data,
                                            io::cancel_token stop = {}) {
    if (lies_at++ == lie) {
      if (admits)
        co_return io::completion<std::size_t>{std::unexpected(io::error::io_failure),
                                              std::move(data)};
      co_return io::completion<std::size_t>{std::size_t{data.size()}, std::move(data)};
    }
    co_return co_await part->program(at, std::move(data), stop);
  }
  auto erase(std::uint64_t at, std::uint64_t bytes, io::cancel_token stop = {}) {
    return part->erase(at, bytes, stop);
  }
  flash::memory_device* part;
  int lie;
  bool admits = false;
  int lies_at = 0;
};

} // namespace

TEST_CASE("kept: a type whose bytes are not all members' is refused") {
  CHECK(kept::no_unused_bytes<settings>);
  CHECK(kept::no_unused_bytes<with_float>);
  CHECK(kept::no_unused_bytes<hole_named>);
  CHECK(!kept::no_unused_bytes<with_hole>);
  CHECK(!kept::no_unused_bytes<with_tail>);
}

TEST_CASE(
    "kept: a value that was saved is there for the next object, and the first load has none") {
  on_each_medium([](auto& medium) {
    if constexpr (!std::decay_t<decltype(medium)>::is_flash) {
      auto kept = medium.template place<settings>();
      CHECK(medium.run(kept.claim()).kind == thrown::none);
    }
    {
      auto kept = medium.template place<settings>();
      const auto first = medium.run(kept.load());
      CHECK(first.kind == thrown::none);
      CHECK(!first.value.has_value());
      CHECK_EQ(medium.run(kept.load_or({.celsius = 7})).value.celsius, 7);
      CHECK(medium.run(kept.save({.celsius = 19})).kind == thrown::none);
      CHECK(medium.run(kept.save({.celsius = -4, .night_from = 23})).kind == thrown::none);
    }
    auto kept = medium.template place<settings>();
    const auto found = medium.run(kept.load());
    REQUIRE(found.value.has_value());
    CHECK((*found.value == settings{.celsius = -4, .night_from = 23}));
    CHECK_EQ(medium.run(kept.load_or({.celsius = 7})).value.celsius, -4);
  });
}

TEST_CASE("kept: nothing outside the two areas is touched") {
  on_each_medium([](auto& medium) {
    using fixture = std::decay_t<decltype(medium)>;
    if constexpr (!fixture::is_flash)
      std::ranges::fill(medium.bytes, std::byte{0x77});
    const auto before = medium.all();
    auto kept = medium.template place<settings>();
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    for (int i = 0; i < 5; ++i)
      CHECK(medium.run(kept.save({.celsius = i})).kind == thrown::none);
    const auto after = medium.all();
    const auto start = static_cast<std::ptrdiff_t>(fixture::first);
    const auto end = start + 2 * static_cast<std::ptrdiff_t>(fixture::area);
    CHECK(std::equal(before.begin(), before.begin() + start, after.begin()));
    CHECK(std::equal(before.begin() + end, before.end(), after.begin() + end));
    CHECK(!std::equal(before.begin() + start, before.begin() + end, after.begin() + start));
  });
}

TEST_CASE("kept: a place with something else in it is refused, and left as it was") {
  on_each_medium([](auto& medium) {
    // One byte is enough, also in the last place where a whole area is looked at.
    medium.put(2 * std::decay_t<decltype(medium)>::area - 1, std::array{std::byte{0x5a}});
    const auto before = medium.all();
    auto kept = medium.template place<settings>();
    const auto saved = medium.run(kept.save({.celsius = 1}));
    CHECK(saved.kind == thrown::state_conflict);
    CHECK(saved.why == kept::error::foreign);
    const auto read = medium.run(kept.load());
    CHECK(read.kind == thrown::state_conflict);
    CHECK(read.why == kept::error::foreign);
    CHECK(before == medium.all());
    CHECK_EQ(medium.changes(), 0u);
  });
}

TEST_CASE("kept: blocks of zeros are somebody's until a person says otherwise") {
  disk d;
  auto kept = d.place<settings>();
  const auto refused = d.run(kept.save({.celsius = 1}));
  CHECK(refused.why == kept::error::foreign);
  CHECK_EQ(d.changes(), 0u);
  CHECK(d.run(kept.claim()).kind == thrown::none);
  CHECK(!d.run(kept.load()).value.has_value());
  CHECK(d.run(kept.save({.celsius = 1})).kind == thrown::none);
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 1);
}

TEST_CASE("kept: another name's value is something else, and claim() takes the place from it") {
  on_each_medium([](auto& medium) {
    auto theirs = medium.template place<settings>("a neighbour");
    CHECK(medium.run(theirs.claim()).kind == thrown::none);
    CHECK(medium.run(theirs.save({.celsius = 30})).kind == thrown::none);
    CHECK(medium.run(theirs.save({.celsius = 31})).kind == thrown::none);
    auto ours = medium.template place<settings>("a neighbou"); // a name's length counts
    const auto refused = medium.run(ours.save({.celsius = 1}));
    CHECK(refused.kind == thrown::state_conflict);
    CHECK(refused.why == kept::error::foreign);
    CHECK_EQ(medium.run(theirs.load_or({})).value.celsius, 31);

    CHECK(medium.run(ours.claim()).kind == thrown::none);
    CHECK(!medium.run(ours.load()).value.has_value());
    CHECK(medium.run(theirs.load()).why == kept::error::foreign);
    CHECK(medium.run(ours.save({.celsius = 1})).kind == thrown::none);
    CHECK_EQ(medium.run(ours.load_or({})).value.celsius, 1);
  });
}

TEST_CASE("kept: claim() empties a place that has a value") {
  on_each_medium([](auto& medium) {
    auto kept = medium.template place<settings>();
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    const auto found = medium.run(kept.load());
    CHECK(found.kind == thrown::none);
    CHECK(!found.value.has_value());
  });
}

TEST_CASE("kept: another version, or another size with the same version, is refused") {
  on_each_medium([](auto& medium) {
    auto kept = medium.template place<settings>("test", 3);
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 30})).kind == thrown::none);
    const auto changes = medium.changes();

    auto other_version = medium.template place<settings>("test", 4);
    auto other_size = medium.template place<new_settings>("test", 3);
    for (const auto& answer : {medium.run(other_version.save({.celsius = 1})),
                               medium.run(other_size.save({.celsius = 1}))}) {
      CHECK(answer.kind == thrown::state_conflict);
      CHECK(answer.why == kept::error::other_version);
    }
    CHECK(medium.run(other_version.load()).why == kept::error::other_version);
    CHECK(medium.run(other_size.load()).why == kept::error::other_version);
    CHECK_EQ(medium.changes(), changes);
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 30);
  });
}

TEST_CASE("kept: a program that has read the older version may write over it, and only then") {
  on_each_medium([](auto& medium) {
    auto old = medium.template place<settings>("test", 1);
    CHECK(medium.run(old.claim()).kind == thrown::none);
    CHECK(medium.run(old.save({.celsius = 30})).kind == thrown::none);

    auto kept = medium.template place<new_settings>("test", 2);
    CHECK(medium.run(kept.template load_as<settings>(5)).why == kept::error::other_version);
    CHECK(medium.run(kept.template load_as<new_settings>(1)).why == kept::error::other_version);
    CHECK(medium.run(kept.save({.celsius = 1})).why == kept::error::other_version);

    const auto found = medium.run(kept.template load_as<settings>(1));
    REQUIRE(found.value.has_value());
    CHECK_EQ(found.value->celsius, 30);
    // Another program's save in between: what was read is not what would be written over.
    CHECK(medium.run(old.save({.celsius = 31})).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 1})).why == kept::error::other_version);

    CHECK_EQ(medium.run(kept.template load_as<settings>(1)).value->celsius, 31);
    CHECK(medium.run(kept.save({.celsius = 31, .night_to = 7})).kind == thrown::none);
    CHECK_EQ(medium.run(kept.load_or({})).value.night_to, 7u);
    CHECK(medium.run(old.save({.celsius = 1})).why == kept::error::other_version);
  });
}

TEST_CASE("kept: two broken copies are damage, which claim() ends, and one is not") {
  on_each_medium([](auto& medium) {
    using fixture = std::decay_t<decltype(medium)>;
    auto kept = medium.template place<settings>();
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 31})).kind == thrown::none);
    std::array<std::size_t, 2> value_at{64, fixture::area + 64};
    const std::int32_t newest = [&] {
      std::int32_t found;
      std::memcpy(&found, medium.bytes.data() + fixture::first + value_at[0], sizeof found);
      return found;
    }();
    if (newest != 31)
      std::swap(value_at[0], value_at[1]);

    medium.bytes[fixture::first + value_at[0]] ^= std::byte{4};
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 30); // the one before it
    medium.bytes[fixture::first + value_at[1]] ^= std::byte{4};
    const auto changes = medium.changes();
    const auto read = medium.run(kept.load());
    CHECK(read.kind == thrown::malformed_data);
    CHECK(read.why == kept::error::damaged);
    CHECK(medium.run(kept.save({.celsius = 1})).why == kept::error::damaged);
    CHECK_EQ(medium.changes(), changes);
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(!medium.run(kept.load()).value.has_value());
    CHECK(medium.run(kept.save({.celsius = 1})).kind == thrown::none);
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 1);
  });
}

TEST_CASE("kept: a copy in a later format is refused, not taken for a stranger's") {
  on_each_medium([](auto& medium) {
    using fixture = std::decay_t<decltype(medium)>;
    auto kept = medium.template place<settings>();
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 30})).kind == thrown::none);
    const auto make = [&](std::size_t area, std::byte format) {
      const auto copy = std::span(medium.bytes).subspan(fixture::first + area, fixture::area);
      copy[7] = format;
      CHECK(put_right(copy));
    };
    for (const std::size_t area : {std::size_t{0}, fixture::area}) {
      make(area, std::byte{3});
      CHECK(medium.run(kept.load()).why == kept::error::other_version);
      CHECK(medium.run(kept.save({.celsius = 1})).why == kept::error::other_version);
      make(area, std::byte{2});
    }
    for (const std::size_t area : {std::size_t{0}, fixture::area})
      make(area, std::byte{3});
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 1})).kind == thrown::none);
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 1);
  });
}

TEST_CASE("kept: the value that is there is not written again") {
  chip c;
  {
    auto kept = c.place<settings>();
    CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
    const auto changes = c.changes();
    CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK_EQ(c.changes(), changes);
  }
  // After a start: two marks, an erase, a copy and its mark, and then nothing again.
  auto kept = c.place<settings>();
  const auto changes = c.changes();
  CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
  CHECK_EQ(c.changes(), changes + 5);
  CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
  CHECK_EQ(c.changes(), changes + 5);

  disk d;
  auto first = d.place<settings>();
  CHECK(d.run(first.claim()).kind == thrown::none);
  CHECK(d.run(first.save({.celsius = 30})).kind == thrown::none);
  auto second = d.place<settings>();
  const auto writes = d.changes();
  CHECK(d.run(second.save({.celsius = 30})).kind == thrown::none);
  CHECK_EQ(d.changes(), writes + 2); // a copy and its mark
  CHECK(d.run(second.save({.celsius = 30})).kind == thrown::none);
  CHECK_EQ(d.changes(), writes + 2);
}

TEST_CASE(
    "kept: a device that fails leaves the old value or the new one, and the next save works") {
  const auto after = [](auto& medium, auto& kept) {
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 30);
    CHECK(medium.run(kept.save({.celsius = 32})).kind == thrown::none);
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 32);
  };
  disk d;
  auto on_blocks = d.place<settings>();
  CHECK(d.run(on_blocks.claim()).kind == thrown::none);
  CHECK(d.run(on_blocks.save({.celsius = 30})).kind == thrown::none);
  d.dev.fail_writes(0, 1000);
  CHECK(d.run(on_blocks.save({.celsius = 31})).kind == thrown::io_failure);
  d.dev.fail_writes(0, 0);
  after(d, on_blocks);
  for (const int bad : {2, 3}) { // the second save's copy, and its mark
    chip c;
    liar part{.part = &c.dev, .lie = bad, .admits = true};
    auto kept = kept::value<settings>(part, {.name = "test", .at = 1});
    CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(c.run(kept.save({.celsius = 31})).kind == thrown::io_failure);
    after(c, kept);
  }
}

TEST_CASE("kept: a failed read reaches the caller") {
  disk d;
  auto kept = d.place<settings>();
  CHECK(d.run(kept.claim()).kind == thrown::none);
  d.dev.fail_reads(0, 1000);
  CHECK(d.run(kept.load()).kind == thrown::io_failure);
  CHECK(d.run(kept.save({})).kind == thrown::io_failure);
}

namespace {
task<void> save_twice_at_once(auto& kept) {
  co_await when_all(kept.save({.celsius = 1}), kept.save({.celsius = 2}));
}
} // namespace

TEST_CASE("kept: a part that says it programmed, and did not, is found out by the save") {
  for (const int lie : {2, 3}) { // the second save's copy, and its mark
    chip c;
    liar part{.part = &c.dev, .lie = lie};
    auto kept = kept::value<settings>(part, {.name = "test", .at = 1});
    CHECK(c.run(kept.save({.celsius = 29})).kind == thrown::none);
    CHECK(c.run(kept.save({.celsius = 30})).kind == thrown::io_failure);
    CHECK_EQ(c.run(kept.load_or({})).value.celsius, 29);
    CHECK(c.run(kept.save({.celsius = 31})).kind == thrown::none);
    CHECK_EQ(c.run(kept.load_or({})).value.celsius, 31);
  }
}

TEST_CASE("kept: a place that is not whole on the device is refused") {
  chip c;
  disk d;
  const auto refused = [](const auto& answer) {
    return answer.kind == thrown::invalid_argument && answer.why == kept::error::no_room;
  };
  auto last_units = kept::value<settings>(c.dev, {.name = "test", .at = 2});
  CHECK(c.run(last_units.save({})).kind == thrown::none);
  for (const std::uint64_t at : {std::uint64_t{3}, std::uint64_t{4}, ~std::uint64_t{0}}) {
    auto off = kept::value<settings>(c.dev, {.name = "test", .at = at});
    CHECK(refused(c.run(off.load())));
    CHECK(refused(c.run(off.save({}))));
    CHECK(refused(c.run(off.claim())));
  }
  for (const std::uint32_t page : {4096u, 8192u, ~0u}) {
    auto off = kept::value<settings>(c.dev, {.name = "test", .at = 2, .page = page});
    CHECK(refused(c.run(off.load())));
  }
  auto last_blocks = kept::value<settings>(d.dev, {.at = 24, .name = "test"});
  CHECK(d.run(last_blocks.claim()).kind == thrown::none);
  for (const std::uint64_t at : {std::uint64_t{25}, std::uint64_t{32}, ~std::uint64_t{0}}) {
    auto off = kept::value<settings>(d.dev, {.at = at, .name = "test"});
    CHECK(refused(d.run(off.load())));
    CHECK(refused(d.run(off.save({}))));
    CHECK(refused(d.run(off.claim())));
  }
}

TEST_CASE("kept: a place on blocks that shares a sector of 4096 bytes is refused") {
  disk d;
  for (const std::uint64_t at : {1u, 4u, 7u, 9u, 23u}) {
    auto beside = kept::value<settings>(d.dev, {.at = at, .name = "test"});
    for (const auto& answer : {d.run(beside.save({})), d.run(beside.claim())}) {
      CHECK(answer.kind == thrown::invalid_argument);
      CHECK(answer.why == kept::error::not_aligned);
    }
    CHECK(d.run(beside.load()).why == kept::error::not_aligned);
  }
  CHECK_EQ(d.changes(), 0u);
}

TEST_CASE("kept: a page that is smaller than the chip's own is refused") {
  chip c;
  for (const std::uint32_t page : {32u, 255u}) {
    auto small = kept::value<settings>(c.dev, {.name = "test", .at = 1, .page = page});
    CHECK(c.run(small.load()).why == kept::error::small_page);
    const auto answer = c.run(small.save({}));
    CHECK(answer.kind == thrown::invalid_argument);
    CHECK(answer.why == kept::error::small_page);
  }
  CHECK_EQ(c.changes(), 0u);
  auto larger = kept::value<settings>(c.dev, {.name = "test", .at = 1, .page = 300});
  CHECK(c.run(larger.save({})).kind == thrown::none);
}

TEST_CASE("kept: the largest value fits, and one byte more is refused") {
  // In flash the marks need nine pages of 256 bytes; an area has 4096 bytes, the head 64.
  constexpr std::size_t in_flash = 4096 - 64 - 9 * 256, on_blocks = 4096 - 64;
  chip c;
  auto fits = c.place<block_of<in_flash>>();
  CHECK(c.run(fits.save(pattern<in_flash>(1))).kind == thrown::none);
  CHECK(c.run(fits.save(pattern<in_flash>(2))).kind == thrown::none);
  CHECK(c.run(fits.load_or({})).value.bytes == pattern<in_flash>(2).bytes);
  auto over = c.place<block_of<in_flash + 1>>();
  CHECK(c.run(over.save({})).why == kept::error::no_room);
  CHECK(c.run(over.load()).why == kept::error::no_room);

  disk d;
  auto claimed = d.place<block_of<on_blocks>>();
  CHECK(d.run(claimed.claim()).kind == thrown::none);
  CHECK(d.run(claimed.save(pattern<on_blocks>(1))).kind == thrown::none);
  CHECK(d.run(claimed.load_or({})).value.bytes == pattern<on_blocks>(1).bytes);
  auto large = d.place<block_of<on_blocks + 1>>();
  CHECK(d.run(large.save({})).why == kept::error::no_room);
}

TEST_CASE("kept: a chip with small erase units takes a small page") {
  loop events;
  std::vector<std::byte> cells(2 * 1024, std::byte{0xff});
  std::vector<flash::unit_state> states(cells.size() / 8, flash::unit_state::erased);
  flash::memory_device dev(events.ex, cells, states,
                           {.program_unit = 8, .erase_unit = 1024, .page = 256});
  const auto run = [&](auto work) {
    return exec::run(events.ex, settle(std::move(work)), events.world);
  };
  auto large = kept::value<settings>(dev, {.name = "test"});
  CHECK(run(large.save({})).why == kept::error::no_room);
  auto kept = kept::value<settings>(dev, {.name = "test", .page = 32});
  for (int i = 1; i < 4; ++i)
    CHECK(run(kept.save({.celsius = i})).kind == thrown::none);
  CHECK_EQ(run(kept.load_or({})).value.celsius, 3);
}

TEST_CASE("kept: a value of many blocks goes in the pieces that the disk takes") {
  std::vector<std::byte> bytes(136 * 512);
  loop events;
  block::memory_device<> dev({.max_transfer_blocks = 3, .volatile_cache = false}, bytes, {}, {});
  using large = block_of<20000>;
  auto kept = kept::value<large>(dev, {.at = 8, .name = "test", .room = 24000});
  const auto run = [&](auto work) { return exec::run(events.ex, settle(std::move(work)), dev); };
  CHECK(run(kept.claim()).kind == thrown::none);
  for (const unsigned seed : {1u, 2u, 3u})
    CHECK(run(kept.save(pattern<20000>(seed))).kind == thrown::none);
  auto again = kept::value<large>(dev, {.at = 8, .name = "test", .room = 24000});
  CHECK(run(again.load_or({})).value.bytes == pattern<20000>(3).bytes);
  CHECK(run(again.save(pattern<20000>(4))).kind == thrown::none);
  CHECK(run(again.load_or({})).value.bytes == pattern<20000>(4).bytes);
  // One that is much longer than what is asked for is checked whole, and is another version.
  auto small = kept::value<settings>(dev, {.at = 8, .name = "test", .room = 24000});
  CHECK(run(small.load()).why == kept::error::other_version);
  CHECK(run(small.claim()).kind == thrown::none);
  CHECK(run(small.save({.celsius = 5})).kind == thrown::none);
  CHECK_EQ(run(small.load_or({})).value.celsius, 5);
}

TEST_CASE("kept: a call while another one of the same object runs panics") {
  CHECK(testing::panics([] {
    chip c;
    auto kept = c.place<settings>();
    (void)c.run(save_twice_at_once(kept));
  }));
}

TEST_CASE("kept: each error has its kind of code and a text of its own") {
  using enum kept::error;
  CHECK(to_errc(foreign) == errc::exists);
  CHECK(to_errc(other_version) == errc::unsupported);
  CHECK(to_errc(damaged) == errc::malformed);
  CHECK(to_errc(no_room) == errc::out_of_range);
  CHECK(to_errc(not_aligned) == errc::invalid_argument);
  CHECK(to_errc(small_page) == errc::invalid_argument);
  CHECK(std::strstr(describe(not_aligned), "multiple of 4096") != nullptr);
  CHECK(std::strstr(describe(small_page), "set `page`") != nullptr);
  CHECK(std::strstr(describe(foreign), "something else") != nullptr);
  CHECK(std::strstr(describe(other_version), "another version") != nullptr);
  CHECK(std::strstr(describe(damaged), "damaged") != nullptr);
  CHECK(std::strstr(describe(no_room), "does not fit") != nullptr);
  CHECK(std::strcmp(describe(static_cast<kept::error>(200)), "unknown error") == 0);
  CHECK(std::strcmp(domain_of(foreign).describe(static_cast<std::uint16_t>(damaged)),
                    describe(damaged)) == 0);
}
