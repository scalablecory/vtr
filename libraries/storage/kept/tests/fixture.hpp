// A place on each kind of medium for the tests, and what a call on it ended with.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/crc32.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

namespace kept_tests {

using vtr::io::testing::thrown;

// Gives the copy at the start of `area` the checksum that its bytes should have, by the
// README's table. False, and nothing done, when it says a size that the area does not have.
inline bool put_right(std::span<std::byte> area) {
  const std::uint32_t size = vtr::load_le32(area.data() + 12);
  if (size > area.size() - 64)
    return false;
  const std::uint32_t format = vtr::crc32_update(vtr::crc32_init, area.subspan(7, 1));
  vtr::store_le32(area.data() + 8,
                  vtr::crc32_final(vtr::crc32_update(format, area.subspan(12, 52 + size))));
  return true;
}

// `kind` and `why` say what was thrown; `why` only for an error of kept's own.
template <class T>
struct ended {
  T value{};
  thrown kind = thrown::none;
  std::optional<vtr::kept::error> why;
  void caught(const vtr::failure& e) {
    kind = vtr::io::testing::kind_of(e);
    using enum vtr::kept::error;
    for (const vtr::kept::error one :
         {foreign, other_version, damaged, no_room, not_aligned, small_page})
      if (e.is(one))
        why = one;
  }
};
struct nothing {};

template <class T>
vtr::task<ended<T>> settle(vtr::task<T> work) {
  ended<T> out;
  try {
    out.value = co_await std::move(work);
  } catch (const vtr::failure& e) {
    out.caught(e);
  }
  co_return out;
}
inline vtr::task<ended<nothing>> settle(vtr::task<void> work) {
  ended<nothing> out;
  try {
    co_await std::move(work);
  } catch (const vtr::failure& e) {
    out.caught(e);
  }
  co_return out;
}

struct loop {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
};

// Four erase units of 4096 bytes; the place is the second and the third.
struct chip : loop {
  static constexpr std::size_t area = 4096, first = 4096;
  static constexpr bool is_flash = true;
  // Like SPI NOR it says that a cut damages pages of 256 bytes, unless `damage` is own_range.
  explicit chip(std::uint32_t program_unit = 16,
                vtr::flash::cut_damage damage = vtr::flash::cut_damage::whole_page)
      : bytes(4 * area, std::byte{0xff}),
        states(bytes.size() / program_unit, vtr::flash::unit_state::erased),
        dev(ex, bytes, states, {.program_unit = program_unit, .damage = damage}) {}
  template <class T>
  auto place(vtr::kept::place_name name = "test", std::uint32_t version = 1) {
    return vtr::kept::value<T>(dev, {.name = name, .at = 1, .version = version});
  }
  template <class T>
  auto run(vtr::task<T> work) {
    return vtr::exec::run(ex, settle(std::move(work)), world);
  }
  // Puts `what` in the place from its byte `at` on, as if somebody had.
  void put(std::size_t at, std::span<const std::byte> what) {
    std::ranges::copy(what, bytes.begin() + static_cast<std::ptrdiff_t>(first + at));
    std::ranges::fill(states, vtr::flash::unit_state::programmed);
  }
  [[nodiscard]] std::vector<std::byte> all() const { return bytes; }
  [[nodiscard]] std::uint64_t changes() const {
    return dev.stats().programs + dev.stats().units_erased;
  }

  std::vector<std::byte> bytes;
  std::vector<vtr::flash::unit_state> states;
  vtr::flash::memory_device dev;
};

// 56 blocks; the place is the 32 from block 8 on, for each copy 8 and 8 for its mark.
struct disk : loop {
  static constexpr std::size_t area = 8192, mark = 4096, first = 8 * 512;
  static constexpr std::uint64_t one = 8, one_mark = 16, two = 24, two_mark = 32; // blocks
  static constexpr bool is_flash = false;
  explicit disk(std::uint32_t most_blocks = 256)
      : bytes(56 * 512),
        dev({.max_transfer_blocks = most_blocks, .volatile_cache = false}, bytes, {}, {}) {}
  template <class T>
  auto place(vtr::kept::place_name name = "test", std::uint32_t version = 1) {
    return vtr::kept::value<T>(dev, {.at = one, .name = name, .version = version});
  }
  template <class T>
  auto run(vtr::task<T> work) {
    return vtr::exec::run(ex, settle(std::move(work)), dev);
  }
  void put(std::size_t at, std::span<const std::byte> what) {
    std::ranges::copy(what, bytes.begin() + static_cast<std::ptrdiff_t>(first + at));
  }
  [[nodiscard]] std::vector<std::byte> all() const { return bytes; }
  [[nodiscard]] std::uint64_t changes() const { return dev.stats().writes; }

  std::vector<std::byte> bytes;
  vtr::block::memory_device<> dev;
};

// `check` for a place in flash and one on blocks.
template <class Check>
void on_each_medium(Check check) {
  {
    chip c;
    check(c);
  }
  {
    disk d;
    check(d);
  }
}

} // namespace kept_tests
