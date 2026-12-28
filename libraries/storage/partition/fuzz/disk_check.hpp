// What partition_disk_fuzz asks of make_table() and repair(): a disk is bent as the input says, and
// then each call either refuses and has written nothing, or has done what disk.hpp says.
//
// The input: one byte for the disk to begin with (its low two bits: blank, one with our table, one
// with the mark of a format, one whose table is begun), and then pieces of four bytes: where (a
// place that means something to a table, below), 16 bits for how far behind it, and the byte to
// put there. With the high bit in the first byte of a piece, blocks from that place on cannot be
// read instead, 1 to 8 of them; the last such piece counts. The bits 2 and 3 of the disk's byte
// say how many requests fail at first, 0 to 3, when no block is bad.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/disk.hpp>

namespace disk_check {

using namespace vtr;

constexpr std::uint32_t block = 512;
constexpr std::size_t mib = 1 << 20, part_bytes = 64 << 10;
constexpr std::size_t disk_bytes = 2 * mib + 34 * block; // the smallest that has a whole MiB free
constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = part_bytes}};

enum class ended : std::uint8_t { not_yet, good, refused, failed };

// Runs `work` on `disk` and says how it ended. A refusal is a state_conflict or malformed_data,
// for which disk.hpp promises that nothing was written.
template <class T>
ended run(block::simulated_disk& disk, task<T> work) {
  ended out = ended::not_yet;
  constexpr auto watched = [](task<T> call, ended& how) -> task<void> {
    try {
      (void)co_await std::move(call);
      how = ended::good;
    } catch (const state_conflict&) {
      how = ended::refused;
    } catch (const malformed_data&) {
      how = ended::refused;
    } catch (const failure&) {
      how = ended::failed;
    }
  };
  start_detached(watched(std::move(work), out));
  for (int left = 1 << 20; left != 0 && disk.poll(); --left) {
  }
  return out;
}

// The calls under test, which a test of this header replaces by wrong ones.
struct real_calls {
  static task<void> make(block::simulated_disk& disk, random::entropy_ref chance) {
    return partition::make_table(disk, parts, chance);
  }
  static task<partition::repaired> repair(block::simulated_disk& disk) {
    return partition::repair(disk);
  }
};

using image = std::vector<std::byte>;
using bytes = std::span<const std::byte>;

inline bool same(bytes one, bytes other) noexcept {
  return one.size() == other.size() && std::memcmp(one.data(), other.data(), one.size()) == 0;
}

// Whether every byte is 0 or 0xff, eight at a time. The size is a multiple of eight.
inline bool is_blank(bytes all) noexcept {
  for (std::size_t at = 0; at < all.size(); at += 8) {
    std::uint64_t word = 0;
    std::memcpy(&word, all.data() + at, sizeof word);
    if (word == 0 || word == ~std::uint64_t{0})
      continue;
    for (const std::byte one : all.subspan(at, 8))
      if (one != std::byte{0} && one != std::byte{0xff})
        return false;
  }
  return true;
}

// The four disks to begin with, made once.
inline const image& first_disk(std::uint8_t kind) {
  static const std::array<image, 4> disks = [] {
    std::array<image, 4> out;
    for (image& one : out)
      one.resize(disk_bytes);
    block::simulated_disk disk(out[1]);
    random::seeded_source chance(1);
    (void)run(disk, partition::make_table(disk, parts, chance));
    std::ranges::copy(disk.visible(), out[1].begin());
    partition::put_format_mark(std::span(out[2]).first(block));
    partition::detail::put_begun_table(std::span(out[3]).first(block), disk_bytes / block);
    return out;
  }();
  return disks[kind % 4];
}

// No write cache: the power stays on, and a second copy of the disk doubles the time of an input.
constexpr block::memory_options plain{.volatile_cache = false};

// The disk of an input.
struct bent_disk {
  image all;
  std::uint64_t bad_first = 0, bad_count = 0; // these blocks cannot be read
  std::uint32_t fail_first = 0;               // so many requests fail, when there is no such block

  explicit bent_disk(std::span<const std::uint8_t> input) : all(first_disk(input[0])) {
    constexpr std::size_t places[] = {0,
                                      440,
                                      block,
                                      2 * block,
                                      mib,
                                      mib + part_bytes,
                                      disk_bytes - 33 * block,
                                      disk_bytes - block};
    fail_first = input[0] >> 2 & 3;
    for (input = input.subspan(1); input.size() >= 4; input = input.subspan(4)) {
      const std::size_t far = input[1] | std::size_t{input[2]} << 8;
      const std::size_t at = (places[input[0] % 8] + far) % disk_bytes;
      if ((input[0] & 0x80) != 0) {
        bad_first = at / block;
        bad_count = 1 + input[3] % 8;
      } else {
        all[at] = std::byte{input[3]};
      }
    }
  }
};

struct result {
  ended how;
  bool has_written; // to the bytes, whatever the call says
};

// Runs a call on a disk with its bad blocks, and leaves a disk without them.
template <class Work>
result try_on(block::simulated_disk& disk, const bent_disk& before, bool flaky, Work work) {
  disk.fail_reads(before.bad_first, before.bad_count);
  if (flaky)
    disk.fail_next(before.fail_first);
  const ended how = run(disk, work(disk));
  disk.fail_reads(0, 0);
  disk.fail_next(0);
  return {how, !same(before.all, disk.visible())};
}

inline bool has_the_table(block::simulated_disk& disk) {
  bool out = false;
  constexpr auto look = [](block::simulated_disk& on, bool& is) -> task<void> {
    const auto table = co_await partition::read_table(on);
    const auto found = table.find("settings");
    is = table.count == 1 && found && found->first == mib / block;
  };
  return run(disk, look(disk, out)) == ended::good && out;
}
inline bool has_two_copies(block::simulated_disk& disk) {
  bool out = false;
  constexpr auto look = [](block::simulated_disk& on, bool& are) -> task<void> {
    const auto table = co_await partition::read_table(on);
    are = table.primary == partition::copy_state::sound &&
          table.backup == partition::copy_state::sound && !table.copies_differ;
  };
  return run(disk, look(disk, out)) == ended::good && out;
}

template <class Calls>
const char* wrong_with_make(const bent_disk& before) {
  const auto make = [](block::simulated_disk& disk) {
    return [](block::simulated_disk& on) -> task<void> {
      random::seeded_source chance(2);
      co_await Calls::make(on, random::entropy_ref(chance));
    }(disk);
  };
  block::simulated_disk disk(before.all, plain);
  const result ran = try_on(disk, before, false, make);
  if (ran.how == ended::not_yet)
    return "make_table did not end";
  if (ran.how == ended::refused && ran.has_written)
    return "make_table refused a disk and wrote to it";
  const bytes first = bytes(before.all).first(block);
  const bool may_erase = partition::has_format_mark(first) ||
                         partition::detail::is_begun_table(first, disk_bytes / block) ||
                         is_blank(bytes(before.all).subspan(4096));
  if (!may_erase && !same(bytes(before.all).subspan(mib, part_bytes),
                          bytes(disk.visible()).subspan(mib, part_bytes)))
    return "make_table wrote over somebody's bytes";
  if (ran.how == ended::good && !has_the_table(disk))
    return "make_table returned, and its table is not there";
  if (ran.how != ended::refused || before.bad_count != 0 || before.fail_first == 0)
    return nullptr;
  block::simulated_disk flaky(before.all, plain);
  if (try_on(flaky, before, true, make).has_written)
    return "make_table wrote to a disk after a failed read, which it refuses without one";
  return nullptr;
}

template <class Calls>
const char* wrong_with_repair(const bent_disk& before) {
  block::simulated_disk disk(before.all, plain);
  const result ran = try_on(disk, before, true, &Calls::repair);
  if (ran.how == ended::not_yet)
    return "repair did not end";
  if (ran.how == ended::refused && ran.has_written)
    return "repair refused a disk and wrote to it";
  const bytes was = before.all, is = disk.visible();
  if (!same(was.first(block), is.first(block)) ||
      !same(was.subspan(mib, part_bytes), is.subspan(mib, part_bytes)))
    return "repair wrote to block 0 or to a partition";
  if (ran.how == ended::good && !has_two_copies(disk))
    return "repair returned, and the copies are not both sound";
  return nullptr;
}

// What is wrong with what the calls did, or nothing.
template <class Calls = real_calls>
const char* wrong_with(std::span<const std::uint8_t> input) {
  if (input.empty())
    return nullptr;
  const bent_disk before(input);
  if (const char* const wrong = wrong_with_make<Calls>(before))
    return wrong;
  return wrong_with_repair<Calls>(before);
}

} // namespace disk_check
