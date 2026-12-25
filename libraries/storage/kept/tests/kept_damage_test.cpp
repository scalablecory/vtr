// kept: places that overlap, copies that are broken in one byte, and a device that misreads.
// Copies that cannot be read at all are in kept_unreadable_test.cpp.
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

// A disk that reads one bit wrong, once, and says nothing.
struct misreader {
  [[nodiscard]] io::block_geometry geometry() const noexcept { return disk->geometry(); }
  template <class Read>
  struct reading {
    bool await_ready() { return read.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) { return read.await_suspend(caller); }
    auto await_resume() {
      auto done = read.await_resume();
      if (is_wrong)
        done.buffer.bytes()[64] ^= std::byte{1}; // the value's first byte
      return done;
    }
    Read read;
    bool is_wrong;
  };
  auto read_blocks(std::uint64_t at, std::uint32_t blocks, lease into, io::cancel_token stop = {}) {
    using inner = decltype(disk->read_blocks(at, blocks, std::move(into), stop));
    return reading<inner>{disk->read_blocks(at, blocks, std::move(into), stop), reads++ == wrong};
  }
  auto write_blocks(std::uint64_t at, lease data, io::cancel_token stop = {},
                    io::block_write how = {}) {
    return disk->write_blocks(at, std::move(data), stop, how);
  }
  auto flush(io::cancel_token stop = {}) { return disk->flush(stop); }
  block::memory_device<>* disk;
  int wrong, reads = 0;
};

} // namespace

TEST_CASE("kept: two places that overlap are found out before one writes over the other") {
  // The second program's first area is the first one's second.
  const auto check = [](auto& medium, auto& first, auto& second) {
    if constexpr (!std::decay_t<decltype(medium)>::is_flash) { // two persons have said so
      CHECK(medium.run(first.claim()).kind == thrown::none);
      CHECK(medium.run(second.claim()).kind == thrown::none);
    } else {
      CHECK(medium.run(first.save({.celsius = 1})).kind == thrown::none);
    }
    CHECK(medium.run(second.save({.celsius = 2})).kind == thrown::none);
    const auto before = medium.all();
    const auto refused = medium.run(first.save({.celsius = 3}));
    CHECK(refused.kind == thrown::state_conflict);
    CHECK(refused.why == kept::error::foreign);
    CHECK(medium.run(first.load()).why == kept::error::foreign);
    CHECK(medium.all() == before);
    CHECK_EQ(medium.run(second.load_or({})).value.celsius, 2);
  };
  chip c;
  auto one = kept::value<settings>(c.dev, {.name = "one", .at = 1});
  auto two = kept::value<settings>(c.dev, {.name = "two", .at = 2});
  check(c, one, two);
  disk d;
  auto low = kept::value<settings>(d.dev, {.at = 8, .name = "one"});
  auto high = kept::value<settings>(d.dev, {.at = 24, .name = "two"});
  check(d, low, high);
}

TEST_CASE("kept: on blocks a neighbour's copies where our marks are are not written over") {
  for (const bool saved : {false, true}) // with a value in force, and right after claim()
    for (const auto [ours, theirs] : {std::array{8u, 16u}, std::array{16u, 8u}}) {
      disk d;
      auto one = kept::value<settings>(d.dev, {.at = ours, .name = "one"});
      auto two = kept::value<settings>(d.dev, {.at = theirs, .name = "two"});
      CHECK(d.run(one.claim()).kind == thrown::none);
      if (saved)
        CHECK(d.run(one.save({.celsius = 1})).kind == thrown::none);
      CHECK(d.run(two.claim()).kind == thrown::none);
      CHECK(d.run(two.save({.celsius = 2})).kind == thrown::none);
      const auto before = d.all();
      const auto refused = d.run(one.save({.celsius = 3}));
      CHECK(refused.kind == thrown::state_conflict);
      CHECK(refused.why == kept::error::foreign);
      CHECK(d.all() == before);
      CHECK_EQ(d.run(two.load_or({})).value.celsius, 2);
      // A person may still say that the place is ours, and then every save works.
      CHECK(d.run(one.claim()).kind == thrown::none);
      for (int i = 4; i < 7; ++i)
        CHECK(d.run(one.save({.celsius = i})).kind == thrown::none);
      CHECK_EQ(d.run(one.load_or({})).value.celsius, 6);
    }
}

TEST_CASE("kept: a broken copy does not pass for one of a later format") {
  on_each_medium([](auto& medium) {
    using fixture = std::decay_t<decltype(medium)>;
    auto kept = medium.template place<settings>();
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 30})).kind == thrown::none);
    CHECK(medium.run(kept.save({.celsius = 31})).kind == thrown::none);
    for (const std::size_t at : {std::size_t{0}, fixture::area}) {
      const auto area = std::span(medium.bytes).subspan(fixture::first + at, fixture::area);
      const std::vector<std::byte> good(area.begin(), area.end());
      area[7] = std::byte{3};
      const auto found = medium.run(kept.load_or({})); // the other copy
      CHECK(found.kind == thrown::none);
      CHECK(found.value.celsius == 30 || found.value.celsius == 31);
      CHECK(put_right(area)); // now it is one
      CHECK(medium.run(kept.load()).why == kept::error::other_version);
      std::ranges::copy(good, area.begin());
    }
    CHECK_EQ(medium.run(kept.load_or({})).value.celsius, 31);
  });
}

TEST_CASE("kept: a value that was read wrong the second time is a failure, not the value") {
  disk d;
  auto before = d.place<settings>();
  CHECK(d.run(before.claim()).kind == thrown::none);
  CHECK(d.run(before.save({.celsius = 30})).kind == thrown::none);
  misreader wrong{.disk = &d.dev, .wrong = 2}; // both copies are looked at; this one is given
  auto kept = kept::value<settings>(wrong, {.at = disk::one, .name = "test"});
  CHECK(d.run(kept.load_or({})).kind == thrown::io_failure);
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 30);
}
