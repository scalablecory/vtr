// partition: what stands before a format that nobody was asked about: find_data() looks whether a
// disk is blank, and begin_format() takes it over so that a cut at any byte leaves a block 0 that
// first_block_says() knows, or the disk as it was.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace pt = vtr::partition;
using pt::contents;
using block_bytes = std::vector<std::byte>;

namespace {

// A disk of any size, whose blocks are blank until one is written; its requests end at once.
struct sparse_disk {
  std::uint64_t blocks = 4096;
  std::uint32_t size = 512, most_at_once = 1024;
  std::byte fill{};
  std::map<std::uint64_t, block_bytes> written{};
  std::optional<std::uint64_t> bad{};                           // this block cannot be read
  std::uint64_t bytes_read = 0;                                 // by all requests
  std::vector<std::pair<std::uint64_t, std::uint64_t>> reads{}; // first, end
  std::vector<std::pair<std::uint64_t, block_bytes>> writes{};  // where, what
  unsigned flushes = 0;
  std::vector<unsigned> flushes_before{}; // each write
  io::cancel_source* stops = nullptr;     // at the read of this number
  std::size_t stops_at = 0;

  std::span<std::byte> at(std::uint64_t lba) {
    return written.try_emplace(lba, block_bytes(size, fill)).first->second;
  }
  io::block_geometry geometry() const {
    return {.block_size = size, .block_count = blocks, .max_transfer_blocks = most_at_once};
  }
  using transfer = task_awaiter<io::completion<std::size_t>>;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, lease buffer,
                       io::cancel_token = {}) {
    return transfer(read(lba, count, std::move(buffer)));
  }
  transfer write_blocks(std::uint64_t lba, lease data, io::cancel_token = {},
                        io::block_write = io::block_write::none) {
    return transfer(write(lba, std::move(data)));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token = {}) {
    ++flushes;
    return task_awaiter<io::outcome<void>>(nothing());
  }

private:
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, lease buffer) {
    reads.emplace_back(lba, lba + count);
    bytes_read += std::uint64_t{count} * size;
    if (stops != nullptr && reads.size() == stops_at)
      stops->request_cancel();
    const std::span<std::byte> to = buffer.spare().first(std::size_t{count} * size);
    if (lba >= blocks || count > blocks - lba || (bad && *bad >= lba && *bad < lba + count))
      co_return io::completion<std::size_t>{std::unexpected(io::error::io_failure),
                                            std::move(buffer)};
    std::ranges::fill(to, fill);
    for (auto one = written.lower_bound(lba); one != written.end() && one->first < lba + count;
         ++one)
      std::ranges::copy(one->second, to.data() + (one->first - lba) * size);
    buffer.commit(static_cast<std::uint32_t>(to.size()));
    co_return io::completion<std::size_t>{to.size(), std::move(buffer)};
  }
  task<io::completion<std::size_t>> write(std::uint64_t lba, lease data) {
    const block_bytes bytes(data.bytes().begin(), data.bytes().end());
    writes.emplace_back(lba, bytes);
    flushes_before.push_back(flushes);
    written[lba] = bytes;
    co_return io::completion<std::size_t>{bytes.size(), std::move(data)};
  }
  static task<io::outcome<void>> nothing() { co_return io::outcome<void>{}; }
};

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

namespace {

void sign(std::span<std::byte> block) {
  block[510] = std::byte{0x55};
  block[511] = std::byte{0xaa};
}
void boot_sector(std::span<std::byte> block, std::string_view name) {
  std::memcpy(block.data(), "\xeb\x58\x90", 3);
  std::memcpy(block.data() + 3, name.data(), 8);
  for (std::size_t at = 11; at < 120; ++at)
    block[at] = static_cast<std::byte>(at);
  if (name == "MSDOS5.0") {
    store_le16(block.data() + 11, 512);
    block[13] = std::byte{8};
    store_le16(block.data() + 14, 32);
    block[16] = std::byte{2};
    block[21] = std::byte{0xf8};
  }
  std::ranges::fill(block.subspan(120, 390), std::byte{0xf4});
  sign(block);
}

struct old_disk {
  std::string name;
  block_bytes first;
};
std::vector<old_disk> old_disks(std::uint32_t size) {
  std::vector<old_disk> all;
  const auto add = [&](std::string name, auto fill) {
    block_bytes block(size);
    fill(std::span(block));
    all.push_back({std::move(name), std::move(block)});
  };
  add("zeros", [](std::span<std::byte>) {});
  add("ones", [](std::span<std::byte> s) { std::ranges::fill(s, std::byte{0xff}); });
  for (const char* const name : {"MSDOS5.0", "EXFAT   ", "NTFS    "})
    add(name, [&](std::span<std::byte> s) { boot_sector(s, name); });
  add("an MBR", [](std::span<std::byte> s) {
    std::ranges::fill(s.first(440), std::byte{0x33});
    const pt::mbr_entry two[] = {{.status = 0x80, .type = 0x0c, .first = 64, .count = 1000},
                                 {.type = 0x83, .first = 2048, .count = 1000}};
    REQUIRE(pt::build_mbr(s, two, 0x12345678, 4096));
  });
  add("a full MBR", [](std::span<std::byte> s) {
    const pt::mbr_entry four[] = {{.type = 0x83, .first = 64, .count = 1000},
                                  {.type = 0x83, .first = 1064, .count = 1000},
                                  {.type = 0x83, .first = 2064, .count = 1000},
                                  {.type = 0x83, .first = 3064, .count = 1032}};
    REQUIRE(pt::build_mbr(s, four, 1, 4096));
  });
  add("GRUB's MBR", [](std::span<std::byte> s) { // begins with a jump, as a volume does
    std::memcpy(s.data(), "\xeb\x63\x90", 3);
    std::ranges::fill(s.subspan(92, 348), std::byte{0xb8});
    const pt::mbr_entry one{.status = 0x80, .type = 0x83, .first = 2048, .count = 2048};
    REQUIRE(pt::build_mbr(s, {&one, 1}, 0x9abcdef0, 4096));
  });
  add("a GPT's MBR", [](std::span<std::byte> s) {
    const pt::mbr_entry one{.type = 0xee, .first = 1, .count = 0xffffffff};
    REQUIRE(pt::build_mbr(s, {&one, 1}, 0));
  });
  add("an MBR without partitions", [](std::span<std::byte> s) {
    s[0] = std::byte{0xfa};
    REQUIRE(pt::build_mbr(s, {}, 7));
  });
  add("something else", [](std::span<std::byte> s) { std::ranges::fill(s, std::byte{0x5a}); });
  return all;
}

contents says(block_bytes block) { return pt::first_block_says(block, 4096); }
bool known(contents what) {
  return what == contents::unfinished_format || what == contents::fat || what == contents::exfat ||
         what == contents::ntfs;
}

task<void> begin(sparse_disk& d, std::span<std::byte> memory, std::string_view name, bool& ok) {
  block_bytes block(512);
  boot_sector(block, name);
  pt::format_head head;
  std::copy_n(block.begin(), head.size(), head.begin());
  auto beginning = pt::begin_format(d, memory, head);
  ok = (co_await std::move(beginning)).has_value();
}

} // namespace

TEST_CASE("partition: a cut at any byte of begin_format() leaves the old disk or a known one") {
  for (const std::uint32_t size : {512u, 4096u})
    for (const char* const to : {"MSDOS5.0", "EXFAT   "})
      for (const old_disk& old : old_disks(size)) {
        sparse_disk d{.size = size};
        d.written[0] = old.first;
        block_bytes memory(size);
        bool ok = false;
        start_detached(begin(d, memory, to, ok));
        REQUIRE(ok);
        const contents at_first = says(old.first);
        const bool was_volume = known(at_first);
        CHECK_EQ(d.writes.size(), was_volume ? 4u : 3u);
        CHECK_EQ(d.flushes, d.writes.size());
        block_bytes before = old.first;
        const bool is_table = at_first == contents::table || at_first == contents::empty_table;
        for (std::size_t number = 0; number < d.writes.size(); ++number) {
          const auto& [where, after] = d.writes[number];
          CHECK_EQ(where, 0u);
          CHECK_EQ(d.flushes_before[number], number);
          const bool is_head = number + 2 == d.writes.size();
          const auto judge = [&](std::size_t from, std::size_t end) {
            block_bytes torn = before;
            std::copy(after.begin() + static_cast<std::ptrdiff_t>(from),
                      after.begin() + static_cast<std::ptrdiff_t>(end),
                      torn.begin() + static_cast<std::ptrdiff_t>(from));
            const contents now = says(torn);
            const bool intact =
                now == at_first &&
                std::equal(torn.begin() + 440, torn.begin() + 512, old.first.begin() + 440);
            // Only the write of the new head touches a table's entries. A disk that is still
            // called one with a table there gets what one gets: somebody is asked, or, without a
            // partition, all of it is looked at again.
            const bool fine = intact || (!is_table && known(now)) ||
                              (is_table && number + 1 >= d.writes.size() && known(now)) ||
                              (is_table && is_head && (known(now) || now == at_first));
            CHECK(fine);
            if (!fine)
              std::printf("%s, %u, write %zu, %zu to %zu: %s\n", old.name.c_str(), size, number,
                          from, end, pt::describe(now));
          };
          for (std::size_t at = 0; at <= size; at += at < 520 ? 1 : 97) {
            judge(0, at);
            judge(at, size);
            for (const std::size_t length : {1u, 2u, 7u, 16u, 130u})
              judge(at, std::min<std::size_t>(at + length, size));
          }
          before = after;
        }
        CHECK(known(says(before)));
      }
}

TEST_CASE("partition: the mark of a format stays off a table, a disk's number and a volume's "
          "fields") {
  for (const old_disk& old : old_disks(4096)) {
    sparse_disk d{.size = 4096};
    d.written[0] = old.first;
    block_bytes memory(4096);
    bool ok = false;
    start_detached(begin(d, memory, "MSDOS5.0", ok));
    REQUIRE(ok);
    const block_bytes& marked = d.writes[d.writes.size() - 3].second;
    CHECK(pt::has_format_mark(marked));
    CHECK(std::equal(marked.begin(), marked.begin() + 120, old.first.begin()));
    CHECK(std::equal(marked.begin() + 440, marked.begin() + 510, old.first.begin() + 440));
    CHECK(std::equal(marked.begin() + 512, marked.end(), old.first.begin() + 512));
    if (says(old.first) == contents::table) { // it is still the same table
      block_bytes now = marked, then = old.first;
      REQUIRE(pt::parse_mbr(now, 4096));
      CHECK(says(now) == contents::table);
    }
    CHECK(!pt::has_format_mark(d.written[0])); // and in the end it is gone
  }
}

TEST_CASE("partition: a table that a PC wrote beside the mark is a table") {
  block_bytes block(512);
  for (std::size_t at = 120; at < 440; ++at)
    block[at] = std::byte{0xf4};
  sparse_disk d;
  d.written[0] = block;
  block_bytes memory(512);
  bool ok = false;
  start_detached(begin(d, memory, "MSDOS5.0", ok));
  REQUIRE(ok);
  block_bytes marked = d.writes[d.writes.size() - 3].second;
  CHECK(says(marked) == contents::unfinished_format);
  const pt::mbr_entry one{.type = 0x0c, .first = 2048, .count = 2048};
  REQUIRE(pt::build_mbr(marked, {&one, 1}, 1, 4096)); // it keeps the first 440 bytes
  CHECK(pt::has_format_mark(marked));
  CHECK(says(marked) == contents::table);
  REQUIRE(pt::build_mbr(marked, {}, 1, 4096)); // and all partitions deleted
  CHECK(says(marked) == contents::empty_table);
}

TEST_CASE("partition: one cell of the mark is enough, and less only in a blank block") {
  const old_disk blank_one = old_disks(512)[0];
  sparse_disk d;
  d.written[0] = blank_one.first;
  block_bytes memory(512);
  bool ok = false;
  start_detached(begin(d, memory, "MSDOS5.0", ok));
  REQUIRE(ok);
  const block_bytes marked = d.writes[0].second;
  const auto with = [&](std::byte fill, std::size_t from, std::size_t count) {
    block_bytes block(512, fill);
    std::copy_n(marked.begin() + static_cast<std::ptrdiff_t>(from), count,
                block.begin() + static_cast<std::ptrdiff_t>(from));
    return pt::has_format_mark(block);
  };
  for (const std::size_t cell : {120u, 200u, 432u}) {
    CHECK(with(std::byte{0x33}, cell, 8));
    CHECK(!with(std::byte{0x33}, cell, 7));
    CHECK(!with(std::byte{0x33}, cell + 1, 7));
    CHECK(with(std::byte{0}, cell, 1));
    CHECK(with(std::byte{0xff}, cell, 1));
  }
  CHECK(!with(std::byte{0}, 120, 0));
  block_bytes other(512);
  std::copy_n(marked.begin() + 120, 8, other.begin() + 128); // in another cell's place
  CHECK(!pt::has_format_mark(other));
}

TEST_CASE("partition: begin_format() ends an exFAT volume's second first block, and no other's") {
  for (const char* const name : {"EXFAT   ", "MSDOS5.0"})
    for (const bool is_volume : {false, true}) {
      sparse_disk d;
      boot_sector(d.at(0), name);
      if (is_volume)
        boot_sector(d.at(12), "EXFAT   ");
      else
        std::ranges::fill(d.at(12), std::byte{0x55});
      const block_bytes twelve = d.written[12];
      block_bytes memory(512);
      bool ok = false;
      start_detached(begin(d, memory, "MSDOS5.0", ok));
      REQUIRE(ok);
      CHECK_EQ(d.written[12] == twelve, !is_volume);
      CHECK(d.written[12][510] == (is_volume ? std::byte{0} : std::byte{0x55}));
      if (is_volume) { // before the new volume's name is in block 0
        CHECK_EQ(d.writes[2].first, 12u);
        CHECK(std::equal(twelve.begin(), twelve.begin() + 510, d.written[12].begin()));
      }
    }
}

TEST_CASE("partition: begin_format() writes over a block 0 that cannot be read") {
  sparse_disk d;
  std::ranges::fill(d.at(0), std::byte{0x5a});
  d.bad = 0;
  block_bytes memory(512, std::byte{0x77});
  bool ok = false;
  start_detached(begin(d, memory, "MSDOS5.0", ok));
  CHECK(ok);
  CHECK_EQ(d.writes.size(), 2u);
  CHECK(says(d.written[0]) == contents::fat);
}
