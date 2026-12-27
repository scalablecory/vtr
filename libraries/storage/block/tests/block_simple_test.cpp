// block in one line: write(), read(), flush() and slice_of(), and the simulated disk that grows.
#include "simple.hpp"

#include <vtr/block/read_write.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <memory>
#include <optional>

using namespace vtr;
using namespace block_tests;
using block::simulated_disk;

namespace {

constexpr std::size_t sector = 512;

// A disk that notes how long the requests are that it gets.
struct noted : simulated_disk {
  using simulated_disk::simulated_disk;
  std::vector<std::uint32_t> written, asked, capacities;
  auto write_blocks(std::uint64_t lba, lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) {
    written.push_back(data.size() / geometry().block_size);
    capacities.push_back(data.capacity());
    return simulated_disk::write_blocks(lba, std::move(data), stop, how);
  }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, lease data, io::cancel_token stop = {}) {
    asked.push_back(count);
    capacities.push_back(data.capacity());
    return simulated_disk::read_blocks(lba, count, std::move(data), stop);
  }
};
static_assert(io::block_device<simulated_disk> && io::block_device<noted>);

bool holds(const simulated_disk& disk, std::uint64_t first, std::span<const std::byte> bytes) {
  const std::size_t at = static_cast<std::size_t>(first) * disk.geometry().block_size;
  return std::ranges::equal(disk.visible().subspan(at, bytes.size()), bytes);
}

} // namespace

TEST_CASE("block::write and read: any number of blocks, from bytes that lie anywhere") {
  for (const std::uint32_t at_once : {1u, 7u, 128u, 4096u})
    for (const std::size_t count : {0u, 1u, 2u, 7u, 8u, 129u, 300u}) {
      noted disk(
          {.blocks = 400, .how = {.max_transfer_blocks = at_once, .buffer_alignment = 4096}});
      const std::vector<std::byte> all = pattern(count * sector + 1);
      const auto bytes = std::span(all).subspan(1); // at an odd address
      REQUIRE(run(disk, block::write(disk, 3, bytes)).good());
      CHECK(holds(disk, 3, bytes));
      CHECK(holds(disk, 0, std::vector<std::byte>(3 * sector)));
      CHECK(holds(disk, 3 + count, std::vector<std::byte>(sector)));
      std::vector<std::byte> back(count * sector + 2);
      REQUIRE(run(disk, block::read(disk, 3, std::span(back).subspan(1, count * sector))).good());
      CHECK(std::ranges::equal(std::span(back).subspan(1, count * sector), bytes));
      CHECK(back.front() == std::byte{} && back.back() == std::byte{});
      // As few requests as the disk and largest_piece allow.
      const std::size_t piece = std::min<std::size_t>(at_once, block::largest_piece / sector);
      CHECK_EQ(disk.written.size(), (count + piece - 1) / piece);
      CHECK_EQ(disk.asked.size(), (count + piece - 1) / piece);
      CHECK_EQ(disk.in_flight(), 0u);
    }
}

TEST_CASE("block::write and read: a block takes a buffer of a block, not of the largest piece") {
  noted disk({.blocks = 400});
  std::vector<std::byte> bytes = pattern(sector);
  REQUIRE(run(disk, block::write(disk, 0, bytes)).good());
  REQUIRE(run(disk, block::read(disk, 0, bytes)).good());
  REQUIRE(disk.capacities.size() == 2u);
  CHECK_EQ(disk.capacities[0], sector);
  CHECK_EQ(disk.capacities[1], sector);
}

TEST_CASE("block::write and read: what is no whole block of the disk is refused, and nothing "
          "written") {
  simulated_disk disk({.blocks = 8});
  std::vector<std::byte> bytes = pattern(9 * sector);
  const auto refused = [&](std::uint64_t first, std::size_t size) {
    const auto part = std::span(bytes).first(size);
    return run(disk, block::write(disk, first, part)).kind == thrown::invalid_argument &&
           run(disk, block::read(disk, first, part)).kind == thrown::invalid_argument;
  };
  CHECK(refused(0, 1));
  CHECK(refused(0, sector + 1));
  CHECK(refused(0, 9 * sector));
  CHECK(refused(7, 2 * sector));
  CHECK(refused(8, sector));
  CHECK(refused(9, 0));
  CHECK(refused(~std::uint64_t{0}, sector));
  CHECK_EQ(disk.stats().writes + disk.stats().reads, 0u);
  CHECK(run(disk, block::write(disk, 8, {})).good()); // nothing, at the end
  CHECK(run(disk, block::write(disk, 7, std::span(bytes).first(sector))).good());
  // A slot without a card: a program that asked too early hears that, and not of its bytes.
  struct empty_slot : simulated_disk {
    using simulated_disk::simulated_disk;
    [[nodiscard]] io::block_geometry geometry() const noexcept {
      io::block_geometry shape = simulated_disk::geometry();
      shape.block_count = 0;
      return shape;
    }
  };
  empty_slot slot({.blocks = 8});
  const auto read = run(slot, block::read(slot, 0, std::span(bytes).first(sector)));
  CHECK(read.kind == thrown::io_failure && read.code == errc::not_connected);
}

TEST_CASE("block::write, read and flush: what the disk cannot do is thrown") {
  simulated_disk disk({.blocks = 8});
  std::vector<std::byte> bytes = pattern(sector);
  const auto io_fails = [&](task<void> work) {
    disk.fail_next(1);
    return run(disk, std::move(work)).threw(thrown::io_failure, errc::io_failure);
  };
  CHECK(io_fails(block::write(disk, 0, bytes)));
  CHECK(io_fails(block::read(disk, 0, bytes)));
  CHECK(io_fails(block::flush(disk)));

  simulated_disk fixed({.blocks = 8, .how = {.read_only = true}});
  CHECK(run(fixed, block::write(fixed, 0, bytes)).threw(thrown::state_conflict, errc::read_only));

  simulated_disk picky({.blocks = 8, .how = {.buffer_alignment = 2 * alloc::page_bytes}});
  CHECK(run(picky, block::write(picky, 0, bytes)).threw(thrown::state_conflict, errc::unsupported));
}

TEST_CASE("block::write, read and flush: a full queue is thrown, not dropped") {
  std::vector<std::byte> media(8 * sector), cache = media, log = media, bytes = pattern(sector);
  block::memory_device<1> disk({}, media, cache, log);
  disk.stall = true;
  ending first;
  start_detached(watched(block::write(disk, 0, bytes), first));
  CHECK(run(disk, block::write(disk, 1, bytes)).threw(thrown::out_of_space, errc::no_buffer_space));
  CHECK(run(disk, block::read(disk, 1, bytes)).threw(thrown::out_of_space, errc::no_buffer_space));
  CHECK(run(disk, block::flush(disk)).threw(thrown::out_of_space, errc::no_buffer_space));
  disk.stall = false;
  while (disk.poll()) {
  }
  CHECK(first.good());
}

TEST_CASE("block::flush: a power cut takes what was written after it, and nothing before") {
  simulated_disk disk({.blocks = 8});
  const std::vector<std::byte> safe = pattern(sector, 1), late = pattern(sector, 2);
  REQUIRE(run(disk, block::write(disk, 0, safe)).good());
  REQUIRE(run(disk, block::flush(disk)).good());
  REQUIRE(run(disk, block::write(disk, 1, late)).good());
  disk.power_cut(block::lose_every_unflushed_write);
  disk.power_on();
  CHECK(holds(disk, 0, safe));
  CHECK(holds(disk, 1, std::vector<std::byte>(sector)));
}

TEST_CASE("block::write and read: a task that is destroyed on its way leaves the disk nothing of "
          "the caller's") {
  simulated_disk disk({.blocks = 8, .how = {.volatile_cache = false}});
  const std::vector<std::byte> wanted = pattern(2 * sector);
  {
    // The media of a disk without a cache gets the bytes when the write completes: after the task
    // and the caller's bytes are gone.
    auto bytes = std::make_unique<std::vector<std::byte>>(wanted);
    std::optional<task<void>> work(block::write(disk, 2, *bytes));
    work->handle().resume();
    REQUIRE(disk.in_flight() == 1u);
    work.reset();
    std::ranges::fill(*bytes, std::byte{0xEE});
  }
  while (disk.poll()) {
  }
  const auto now = disk.media().subspan(2 * sector, 2 * sector);
  CHECK(std::ranges::equal(now, wanted) || std::ranges::equal(now, std::vector<std::byte>(1024)));
  {
    auto out = std::make_unique<std::vector<std::byte>>(2 * sector, std::byte{0x11});
    std::optional<task<void>> work(block::read(disk, 2, *out));
    work->handle().resume();
    work.reset();
    while (disk.poll()) {
    }
    CHECK(std::ranges::equal(*out, std::vector<std::byte>(2 * sector, std::byte{0x11})));
  }
  CHECK_EQ(disk.in_flight(), 0u);
}

TEST_CASE("block::slice_of: a part of a disk, or a throw when the disk does not have it") {
  simulated_disk disk({.blocks = 8});
  auto part = block::slice_of(disk, 2, 3);
  const std::vector<std::byte> bytes = pattern(3 * sector);
  REQUIRE(run(disk, block::write(part, 0, bytes)).good());
  CHECK(holds(disk, 2, bytes));
  CHECK(run(disk, block::write(part, 1, bytes)).kind == thrown::invalid_argument);
  CHECK_EQ(block::slice_of(disk, 0, 8).geometry().block_count, 8u);

  auto volatile slice_of = &block::slice_of<simulated_disk>;
  const auto refused = [&](std::uint64_t first, std::uint64_t count) {
    try {
      (void)slice_of(disk, first, count);
      return false;
    } catch (const invalid_argument& e) {
      return e.code() == errc::out_of_range;
    }
  };
  CHECK(refused(0, 0));
  CHECK(refused(0, 9));
  CHECK(refused(7, 2));
  CHECK(refused(8, 1));
  CHECK(refused(2, ~std::uint64_t{0}));
}

namespace {

constexpr std::uint32_t buffer_bytes = 32768;
struct contract_fixture {
  explicit contract_fixture(const block::memory_options& how) : disk({.blocks = 256, .how = how}) {}
  alignas(4096) std::byte memory[buffer_pool::memory_required(buffer_bytes, 12)];
  buffer_pool pool{memory, buffer_bytes, 12};
  simulated_disk disk;
  simulated_disk& device() { return disk; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  bool run(task<void> work) { return block_tests::run(disk, std::move(work)).good(); }
  void lose_unflushed() {
    disk.power_cut(block::lose_every_unflushed_write);
    disk.power_on();
  }
  void fail_device() { disk.fail_next(~std::uint32_t{0}); }
};

} // namespace

TEST_CASE("block::simulated_disk: passes the block contract, with a cache and without") {
  for (const bool cached : {true, false}) {
    const auto f = std::make_unique<contract_fixture>(
        block::memory_options{.volatile_cache = cached, .shuffle_completions = true});
    for (const char* name : io::testing::block_case_names) {
      const auto seen = io::testing::run_block_case(*f, name);
      if (!seen.ok())
        std::fprintf(stderr, "  %s, line %d: %s\n", seen.suite_case, seen.line, seen.expr);
      CHECK(seen.ok());
    }
  }
}

TEST_CASE("block::simulated_disk: no number of requests at the same time fills its queue") {
  for (const bool cached : {true, false}) {
    simulated_disk disk({.blocks = 3000, .how = {.volatile_cache = cached}});
    const std::vector<std::byte> bytes = pattern(3000 * sector);
    std::vector<ending> ends(3000);
    for (std::size_t i = 0; i < ends.size(); ++i)
      start_detached(
          watched(block::write(disk, i, std::span(bytes).subspan(i * sector, sector)), ends[i]));
    CHECK_EQ(disk.in_flight(), 3000u);
    while (disk.poll()) {
    }
    CHECK(std::ranges::all_of(ends, &ending::good));
    CHECK(holds(disk, 0, bytes));
  }
}

TEST_CASE("block::simulated_disk: it never flushes by itself, so a forgotten flush shows") {
  simulated_disk disk({.blocks = 4});
  const std::vector<std::byte> bytes = pattern(sector);
  for (int i = 0; i < 2000; ++i)
    REQUIRE(run(disk, block::write(disk, 1, bytes)).good());
  CHECK_EQ(disk.unflushed(), 2000u);
  CHECK_EQ(disk.stats().destages, 0u);
  disk.power_cut(block::lose_every_unflushed_write);
  disk.power_on();
  CHECK(holds(disk, 0, std::vector<std::byte>(4 * sector)));
}

TEST_CASE("block::simulated_disk: two writes at once to one block make no other write safe") {
  const auto bytes = [](std::uint8_t what, std::size_t blocks) {
    return std::vector<std::byte>(blocks * sector, std::byte{what});
  };
  const auto a = bytes(0xa, 2), b = bytes(0xb, 2), c = bytes(0xc, 1), other = bytes(0xd, 1);
  for (const bool flushed : {false, true}) {
    simulated_disk disk({.blocks = 8});
    REQUIRE(run(disk, block::write(disk, 6, other)).good());
    REQUIRE(run(disk, block::write(disk, 0, a)).good());
    // On their way together: b over the end of a, and c over the end of b.
    ending of_b, of_c;
    start_detached(watched(block::write(disk, 1, b), of_b));
    start_detached(watched(block::write(disk, 2, c), of_c));
    while (disk.poll()) {
    }
    REQUIRE(of_b.good() && of_c.good());
    if (flushed)
      REQUIRE(run(disk, block::flush(disk)).good());
    disk.power_cut(block::lose_every_unflushed_write);
    disk.power_on();
    CHECK(holds(disk, 0, bytes(0xa, 1))); // a went before b, which waited for nothing else
    CHECK(holds(disk, 1, bytes(0xb, 1)));
    CHECK(holds(disk, 2, bytes(flushed ? 0xc : 0xb, 1)));
    CHECK(holds(disk, 6, bytes(flushed ? 0xd : 0, 1)));
  }
}

TEST_CASE("block::simulated_disk: made of contents, or of a number of blocks, or refused") {
  const std::vector<std::byte> image = pattern(4 * 4096);
  const simulated_disk disk(image, {.block_size = 4096});
  CHECK_EQ(disk.geometry().block_count, 4u);
  CHECK(std::ranges::equal(disk.media(), image));
  CHECK(std::ranges::equal(disk.visible(), image));

  const auto refused = [](std::uint64_t blocks, std::uint32_t block_size) {
    try {
      const simulated_disk none({.blocks = blocks, .how = {.block_size = block_size}});
      return false;
    } catch (const invalid_argument&) {
      return true;
    }
  };
  CHECK(refused(0, 512));
  CHECK(refused(8, 0));
  CHECK(refused(8, 256));
  CHECK(refused(8, 1000));
  bool threw = false;
  try {
    const simulated_disk uneven{std::span(image).first(513)};
  } catch (const invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
  threw = false;
  try {
    const simulated_disk huge({.blocks = ~std::uint64_t{0}});
  } catch (const out_of_space&) {
    threw = true;
  }
  CHECK(threw);
}
