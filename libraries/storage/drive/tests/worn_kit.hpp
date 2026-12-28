// Cards that have lost sectors, for the tests of what a drive does with the second copies on them.
#pragma once

#include "erase_kit.hpp"
#include "kit.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace drive_tests {

inline constexpr std::string_view large = "/large.bin";
inline constexpr std::size_t blocks = 72'000; // FAT32 with clusters of one block, and room for it
inline constexpr std::size_t part_at = 2048;  // where a test's partition begins

// Bytes of which each piece is another one.
inline std::string long_text() {
  std::string text;
  while (text.size() < 100'000)
    text += "line " + std::to_string(text.size()) + "\n";
  return text;
}

// A card whose sectors a test can lose. The first write to one makes it sound again.
struct worn {
  explicit worn(std::vector<std::byte> bytes)
      : one(std::move(bytes)), health(one.dev.geometry().block_count) {
    one.dev.torn_blocks_fail(health);
  }
  void lose(std::size_t lba) { health[lba] = block::block_health::unreadable; }
  [[nodiscard]] bool is_lost(std::size_t lba) const {
    return health[lba] == block::block_health::unreadable;
  }
  card one;
  std::vector<block::block_health> health;
};

// The volume with this program's file and a large one, at `first` of a card without a table.
inline std::vector<std::byte> made(std::size_t first = 0, bool with_ours = true,
                                   std::uint32_t number = 1) {
  card blank(first + blocks);
  bare_volume v(blank, first, blocks);
  kit::system::format_options how{.sectors_per_cluster = 1, .label = "OTHER"};
#if !defined(DRIVE_TESTS_EXFAT)
  how.type = fat::format_options::type_choice::fat32; // the one FAT with a copy of sector 0
  how.volume_id = number;
#else
  how.serial = number;
#endif
  REQUIRE(run(v.dev, kit::system::format(v.blocks, v.memory, how)).value->has_value());
  REQUIRE(v.mount());
  if (with_ours)
    v.put(ours, "1\n");
  v.put(large, long_text());
  REQUIRE(v.unmount());
  return v.bytes;
}
inline std::vector<std::byte> in_a_partition() {
  std::vector<std::byte> bytes = made(part_at);
  const pt::mbr_entry one[] = {{.type = 0x0c, .first = part_at, .count = blocks}};
  REQUIRE(pt::build_mbr(std::span(bytes).first(512), one, 7));
  return bytes;
}

// A reader that goes on with the next card at read number `at`: that read fails, or the one before
// it did, since it was of the block that the first card has lost.
class swapping : public slot {
public:
  std::uint32_t finds = 1;
  card* next = nullptr;
  unsigned at = 0;
  std::uint64_t lost = ~std::uint64_t{0};
  bool swapped = false;
  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds; }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    if (!swapped && at != 0 && --at == 0) {
      swapped = true;
      ++finds;
      if (!has_failed_)
        fail_at = fail_count = 1;
      swap_unnoticed(*next);
    }
    has_failed_ = lost >= lba && lost - lba < count;
    return slot::read_blocks(lba, count, std::move(buffer), stop);
  }

private:
  bool has_failed_ = false; // the last read
};

// Somebody with a drive on such a card.
template <class Slot>
struct user {
  explicit user(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  auto append(std::string_view path, std::string_view text) {
    return run(in, on.append(path, text));
  }
  std::string load(std::string_view path) {
    std::vector<char> memory(200'000);
    const auto got = run(in, on.load(path, std::span(memory)));
    return got.ok() ? text_of(*got.value) : got.text;
  }
  Slot in;
  kit::drive<Slot> on;
};

inline unsigned faults_of(card& one, std::size_t first = 0) {
  bare_volume v(one, first, first == 0 ? 0 : blocks);
  REQUIRE(v.mount(true));
  return v.faults();
}

} // namespace drive_tests
