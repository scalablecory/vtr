// What the tests of disk.hpp share: disks in memory, a runner that tells what a call threw, and
// bytes that other systems leave.
#pragma once

#include <algorithm>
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
#include <vtr/io/testing/thrown.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/disk.hpp>

namespace disk_tests {

using namespace vtr;
using block::simulated_disk;
using io::testing::thrown;
using image = std::vector<std::byte>;

// How a call ended: what it gave, or the kind of what it threw and its code.
template <class T = bool>
struct ending {
  std::optional<T> value;
  thrown kind = thrown::none;
  std::optional<partition::disk_error> why{}; // when it is one
  std::optional<partition::error> table{};    // when it is one of a table's
  errc code{};
  [[nodiscard]] bool good() const { return value.has_value(); }
  [[nodiscard]] bool threw(partition::disk_error wanted) const { return why == wanted; }
};

template <class T, class Out>
task<void> watched(task<T> work, ending<Out>& out) {
  try {
    if constexpr (std::is_void_v<T>) {
      co_await std::move(work);
      out.value = true;
    } else {
      out.value.emplace(co_await std::move(work));
    }
  } catch (const failure& e) {
    out.kind = io::testing::kind_of(e);
    out.code = e.code();
    if (e.domain() == &domain_of(partition::error::io))
      out.table = static_cast<partition::error>(e.detail());
    else if (e.domain() != nullptr)
      out.why = static_cast<partition::disk_error>(e.detail());
  }
}

// Runs `work` for as long as `disk` has something to answer.
template <class D, class T>
auto run(D& disk, task<T> work) {
  ending<std::conditional_t<std::is_void_v<T>, bool, T>> out;
  start_detached(watched(std::move(work), out));
  while (disk.poll()) {
  }
  return out;
}

constexpr std::uint64_t mib = 1 << 20;
constexpr partition::new_partition door[] = {{.name = "settings", .bytes = mib}, {.name = "log"}};

inline ending<> make(simulated_disk& disk, std::span<const partition::new_partition> parts = door,
                     std::uint64_t seed = 1) {
  random::seeded_source chance(seed);
  return run(disk, partition::make_table(disk, parts, chance));
}

inline image bytes_of(const simulated_disk& disk) {
  return {disk.visible().begin(), disk.visible().end()};
}

// A disk of so many MiB in blocks of `size`, filled with `fill`.
inline image blank(std::uint64_t mebibytes = 8, std::byte fill = std::byte{0}) {
  return image(static_cast<std::size_t>(mebibytes * mib), fill);
}
// The disk that make_table() makes of a blank one.
inline image made(std::uint32_t block_size = 512, std::uint64_t mebibytes = 8) {
  simulated_disk disk(blank(mebibytes), {.block_size = block_size});
  (void)make(disk);
  return bytes_of(disk);
}

inline bool is_whole(simulated_disk& disk) {
  const auto found = run(disk, partition::read_table(disk));
  return found.good() && found.value->k == partition::kind::gpt &&
         found.value->primary == partition::copy_state::sound &&
         found.value->backup == partition::copy_state::sound && !found.value->copies_differ;
}

// One small partition on a disk that is hardly larger: each cut has a disk of its own, and the
// zeros are two writes.
constexpr std::uint64_t settings_bytes = 128 << 10;
constexpr partition::new_partition only_settings[] = {
    {.name = "settings", .bytes = settings_bytes}};
constexpr std::size_t small_disk = 2304 * 1024;

// The disks that make_table() takes for new ones.
inline std::vector<image> new_disks() {
  const image zeros(small_disk);
  std::vector<image> out = {zeros, image(small_disk, std::byte{0xff}), zeros, zeros};
  (void)partition::build_mbr(std::span(out[2]).first(512), {}, 0x12345678);
  partition::put_format_mark(std::span(out[3]).first(512));
  return out;
}

// A disk that gives no answer for the blocks from `first` to `end`, which is another failure than a
// bad block's.
struct silent_disk : simulated_disk {
  using simulated_disk::simulated_disk;
  std::uint64_t first = 0, end = 0;
  auto read_blocks(std::uint64_t at, std::uint32_t count, lease buffer,
                   io::cancel_token stop = {}) {
    if (at < end && at + count > first)
      raise<io_failure>(errc::timed_out);
    return simulated_disk::read_blocks(at, count, std::move(buffer), stop);
  }
};

inline void put(image& on, std::size_t at, std::string_view text) {
  std::memcpy(on.data() + at, text.data(), text.size());
}

} // namespace disk_tests
