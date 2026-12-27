// partition: find_data(), which looks whether a disk is blank before a format that nobody was asked
// about: what it sees, how much it reads, and what stops it.
#include "sparse_disk.hpp"

#include <algorithm>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/look.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace pt = vtr::partition;

namespace {

using searched = std::expected<pt::data_search, pt::error>;
task<void> keep(task<searched> work, searched& out) { out = co_await std::move(work); }

searched look(sparse_disk& d, std::uint64_t from = 0, io::cancel_token stop = {},
              std::size_t memory = 65536) {
  block_bytes bytes(memory);
  lease scratch = lease::borrow(bytes);
  searched out = std::unexpected(pt::error::loop);
  d.reads.clear();
  d.bytes_read = 0;
  start_detached(keep(pt::find_data(d, scratch, from, stop), out));
  CHECK_EQ(scratch.capacity(), memory); // it is back, and empty
  CHECK_EQ(scratch.size(), 0u);
  return out;
}
bool blank(sparse_disk& d) {
  const auto found = look(d);
  REQUIRE(found);
  return found->what == pt::data_search::blank;
}

constexpr std::uint64_t mib = 2048; // blocks of 512 bytes

using looked = std::expected<void, pt::error>;
task<void> keep(task<looked> work, looked& out) { out = co_await std::move(work); }

template <class Disk>
looked ask(Disk& d, lease& scratch, pt::search& what) {
  looked out = std::unexpected(pt::error::loop);
  start_detached(keep(pt::look(d, scratch, what), out));
  return out;
}

// Says that its reads went well, and gives a block less than it was asked for.
struct short_disk : sparse_disk {
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, lease buffer,
                       io::cancel_token stop = {}) {
    return sparse_disk::read_blocks(lba, count - 1, std::move(buffer), stop);
  }
};

} // namespace

TEST_CASE("partition: find_data() sees any byte in the first 16 MiB and the last 2 MiB") {
  for (const std::uint64_t blocks : {64 * mib, 2048 * mib, std::uint64_t{2'000'000'000}})
    for (const std::byte fill : {std::byte{0}, std::byte{0xff}})
      for (const std::uint64_t lba : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{62},
                                      16 * mib - 1, blocks - 2 * mib, blocks - 1}) {
        sparse_disk d{.blocks = blocks, .fill = fill};
        CHECK(blank(d));
        for (const std::size_t at : {0u, 511u}) {
          d.written.clear();
          d.at(lba)[at] ^= std::byte{1};
          const auto found = look(d);
          REQUIRE(found);
          CHECK(found->what == pt::data_search::data);
          CHECK_EQ(found->block, lba);
        }
      }
}

TEST_CASE("partition: find_data() looks at each power of two and at whole MiB in between") {
  sparse_disk d{.blocks = 1'953'525'168}; // 1 TB
  for (std::uint64_t at = 16 * mib; at < d.blocks; at *= 2)
    for (const std::uint64_t behind : {0, 2, 128, 255}) { // ext4's begins at 2, btrfs's at 128
      d.written.clear();
      d.at(at + behind)[0] = std::byte{1};
      CHECK(!blank(d));
    }
  d.written.clear();
  CHECK(blank(d));
  const auto reads = d.reads;
  // A volume that is used all over is met wherever it lies, when it has a 128th of the disk.
  std::uint64_t longest = 0, before = 0;
  std::vector<std::uint64_t> places;
  for (const auto& [first, end] : reads)
    places.push_back(first);
  std::ranges::sort(places);
  for (const std::uint64_t place : places) {
    longest = std::max(longest, place - before);
    before = place;
  }
  CHECK(longest <= d.blocks / 128 + mib);
  // What lies between the places is not seen.
  d.at(16 * mib + 256)[0] = std::byte{1};
  CHECK(blank(d));
}

TEST_CASE("partition: find_data() reads little of a large disk and all of a small one") {
  for (const std::uint64_t blocks :
       {35 * mib, 4096 * mib, std::uint64_t{1'953'525'168}, ~std::uint64_t{0} >> 12}) {
    sparse_disk d{.blocks = blocks};
    CHECK(blank(d));
    CHECK(d.bytes_read <= 39u << 20);
    CHECK(d.bytes_read >= 18u << 20);
  }
  for (const std::uint64_t blocks : {std::uint64_t{1}, std::uint64_t{33}, 34 * mib}) {
    sparse_disk d{.blocks = blocks};
    CHECK(blank(d));
    CHECK_EQ(d.bytes_read, blocks * 512);
    std::uint64_t next = 0;
    for (const auto& [first, end] : d.reads) {
      CHECK_EQ(first, next);
      next = end;
    }
    CHECK_EQ(next, blocks);
  }
  // In blocks of 4096 bytes the places are the same bytes.
  sparse_disk large{.blocks = 1 << 20, .size = 4096};
  CHECK(blank(large));
  CHECK(large.bytes_read <= 39u << 20);
  large.at(4096)[4095] = std::byte{1}; // at 16 MiB
  CHECK(!blank(large));
}

TEST_CASE("partition: find_data() begins where it is told to, and reads as much as it may") {
  sparse_disk d{.blocks = 100};
  d.at(0)[5] = std::byte{1};
  CHECK(look(d)->what == pt::data_search::data);
  CHECK(look(d, 1)->what == pt::data_search::blank);
  CHECK_EQ(d.bytes_read, 99u * 512);
  d.most_at_once = 7;
  CHECK(look(d, 1)->what == pt::data_search::blank);
  CHECK_EQ(d.reads.size(), 15u);
  CHECK(look(d, 1, {}, 3 * 512 + 1)->what == pt::data_search::blank);
  CHECK_EQ(d.reads.size(), 33u);
  CHECK(look(d, 1, {}, 511) == std::unexpected(pt::error::too_short));
  d.blocks = 0;
  CHECK(look(d) == std::unexpected(pt::error::io));
}

TEST_CASE("partition: a block of zeros and one of ones are blank, and one of both is not") {
  sparse_disk d;
  std::ranges::fill(d.at(7), std::byte{0xff});
  CHECK(blank(d));
  d.at(7)[100] = std::byte{0};
  CHECK(!blank(d));
  std::ranges::fill(d.at(7), std::byte{0x5a});
  CHECK(!blank(d));
}

TEST_CASE("partition: a disk that cannot be read, or a search that was stopped, is not blank") {
  sparse_disk d{.blocks = 1000 * mib};
  for (const std::uint64_t lba : {std::uint64_t{0}, 16 * mib - 1, 1000 * mib - 1}) {
    d.bad = lba;
    CHECK(look(d) == std::unexpected(pt::error::io));
  }
  d.bad.reset();
  sparse_disk none{.blocks = 0}, takes_none{.most_at_once = 0};
  CHECK(look(none) == std::unexpected(pt::error::io));
  CHECK(look(takes_none) == std::unexpected(pt::error::too_short));
  io::cancel_source early;
  early.request_cancel();
  CHECK(look(d, 0, early.token())->what == pt::data_search::stopped);
  CHECK_EQ(d.reads.size(), 0u);
  for (const std::size_t number : {1u, 40u}) {
    io::cancel_source stop;
    d.stops = &stop;
    d.stops_at = number;
    CHECK(look(d, 0, stop.token())->what == pt::data_search::stopped);
    CHECK_EQ(d.reads.size(), number); // no more after it
  }
}

TEST_CASE("partition: look() asks several questions of one disk with one buffer") {
  sparse_disk d{.blocks = 1000 * mib};
  d.at(40)[7] = std::byte{1};
  std::ranges::copy(std::as_bytes(std::span("LABELONE", 8)), d.at(1).begin()); // LVM's
  block_bytes bytes(4096);
  lease scratch = lease::borrow(bytes);
  pt::search_for_mark marks(d.geometry());
  REQUIRE(ask(d, scratch, marks));
  REQUIRE(marks.found());
  CHECK_EQ(marks.found()->at, 512u);
  pt::search_for_data data(d.geometry(), scratch.capacity(), 2);
  d.reads.clear();
  std::ranges::fill(bytes, std::byte{1});
  scratch.commit(512); // what it held before is not taken for a block of the disk
  REQUIRE(ask(d, scratch, data));
  CHECK(data.found().what == pt::data_search::data);
  CHECK_EQ(data.found().block, 40u);
  REQUIRE(d.reads.size() == 5); // 8 blocks at a time, from block 2
  CHECK(d.reads.back() == std::pair(std::uint64_t{34}, std::uint64_t{42}));
  CHECK_EQ(scratch.capacity(), 4096u);
  CHECK_EQ(scratch.size(), 0u);
}

TEST_CASE("partition: a search whose look() failed has found nothing") {
  short_disk d{{.blocks = 1000 * mib}};
  block_bytes bytes(4096), none(511);
  lease scratch = lease::borrow(bytes), small = lease::borrow(none);
  pt::search_for_data data(d.geometry(), scratch.capacity());
  CHECK(data.found().what == pt::data_search::stopped);
  CHECK(ask(d, small, data) == std::unexpected(pt::error::too_short));
  CHECK_EQ(d.reads.size(), 0u);
  CHECK(ask(d, scratch, data) == std::unexpected(pt::error::io));
  CHECK_EQ(d.reads.size(), 1u);
  CHECK(data.found().what == pt::data_search::stopped);
  CHECK_EQ(scratch.capacity(), 4096u); // it is back, and empty
  CHECK_EQ(scratch.size(), 0u);
}

TEST_CASE("partition: a disk that names no size for its transfers is read block by block") {
  sparse_disk d{.blocks = 100, .most_at_once = 0};
  block_bytes bytes(4096);
  lease scratch = lease::borrow(bytes);
  pt::search_for_data data(d.geometry(), scratch.capacity());
  REQUIRE(ask(d, scratch, data));
  CHECK(data.found().what == pt::data_search::blank);
  CHECK_EQ(d.reads.size(), 100u);
}

TEST_CASE("partition: a GPT without partitions is no data, and one with a partition is") {
  const pt::guid id = pt::guid::parse("11111111-2222-3333-4444-555555555555");
  const pt::gpt_spec one{.type = pt::type_guid::linux_data, .first = 2048, .last = 3000};
  for (const bool has_one : {false, true}) {
    block_bytes image(4096 * 512);
    REQUIRE(pt::build_gpt(image, 512, id, std::span(&one, has_one)));
    sparse_disk d;
    for (std::uint64_t lba = 1; lba < 4096; ++lba)
      std::ranges::copy(std::span(image).subspan(lba * 512, 512), d.at(lba).begin());
    CHECK_EQ(blank(d), !has_one);
    // Without the entries the header still says that there were some.
    if (has_one) {
      for (const std::uint64_t lba : {std::uint64_t{2}, std::uint64_t{4096 - 33}})
        std::ranges::fill(d.at(lba), std::byte{0});
      CHECK_EQ(look(d)->block, 1u);
    } else {
      d.at(1)[60] ^= std::byte{1}; // not sound: nobody knows what it was
      CHECK_EQ(look(d)->block, 1u);
    }
  }
}
