// A disk in memory for a program's tests, made in one line:
//
//   block::simulated_disk disk({.blocks = 8});    // blank, with a write cache as disks have
//   block::simulated_disk disk(image);            // holds a copy of these bytes
//   exec::run(save(disk), disk);
//   disk.power_cut({.seed = 1});                  // what was not flushed may be gone
//   disk.power_on();
//
// It is a memory_device, with all of its faults (memory_device.hpp says what each does), and owns
// what that one borrows: the blocks, the write cache, and a log of the writes that were not
// flushed. The log and the queue grow with what the program asks for, so no number of requests at
// the same time fills the queue, and no number of writes makes the disk flush by itself, which
// would hide a flush that the program forgot. Without memory a request ends with no_buffer_space at
// once.
//
// at_every_cut.hpp cuts its power at each write of a program. Both are for tests on a PC: an image,
// which has no std::vector, gives a memory_device memory of its own.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/growing_op_table.hpp>

namespace vtr::block {

namespace detail {

// The device_tables of a device that grows. Its log is a vector too, which `log` is a view of.
template <>
struct device_tables<0, 0> {
  static constexpr bool grows = true;
  static constexpr std::uint32_t queue_depth = UINT32_MAX;
  using table_type = io::growing_op_table<mem_payload>;
  using done_type = std::vector<done_entry>;
  // The records, and the log's bytes.
  struct records_type : std::vector<pending_write> {
    std::vector<std::byte> log;
  };

  static table_type make_table() noexcept {
    return table_type(io::op_page_source{
        nullptr, [](void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); },
        [](void*, void* memory, std::size_t bytes) noexcept {
          alloc::pages::deallocate(memory, bytes);
        }});
  }

  // Room for one more in each, and for `log_bytes` in the log. False without memory.
  static bool make_room(done_type& done, std::size_t done_count, records_type& records,
                        std::size_t record_count, std::span<std::byte>& log,
                        std::size_t log_bytes) noexcept {
    try {
      if (done_count == done.size())
        done.resize(std::max<std::size_t>(2 * done_count, 8));
      if (record_count == records.size())
        records.resize(std::max<std::size_t>(2 * record_count, 8));
      if (log_bytes > records.log.size()) {
        records.log.resize(std::max(2 * records.log.size(), log_bytes));
        log = records.log;
      }
      return true;
    } catch (const std::bad_alloc&) {
      return false;
    }
  }
};

// The blocks and the cache, which are there before the device and after it.
struct disk_memory {
  std::vector<std::byte> media, cache;
  std::vector<block_health> health; // empty until torn_blocks_fail()
};

} // namespace detail

// What a simulated disk is made of. `how` has the block size, whether it has a write cache, whether
// it is read-only, and more.
struct simulated_options {
  std::uint64_t blocks = 0; // no default: a disk has a size
  memory_options how{};
};

// See the top of this file. media() gives the bytes that are safe, and visible() what a read sees.
// Throws: `invalid_argument` for a disk without a block, contents that are no whole number of
// blocks, or a block size that is no power of two from 512 on; std::bad_alloc.
class simulated_disk : detail::disk_memory, public memory_device<0, 0> {
public:
  explicit simulated_disk(const simulated_options& options)
      : simulated_disk(std::vector<std::byte>(bytes_of(options)), options.how) {}
  // One that holds these bytes.
  explicit simulated_disk(std::span<const std::byte> contents, const memory_options& how = {})
      : simulated_disk(std::vector<std::byte>(contents.begin(), contents.end()), how) {}
  explicit simulated_disk(std::vector<std::byte> contents, const memory_options& how = {})
      : disk_memory{checked(std::move(contents), how), {}, {}},
        memory_device<0, 0>(how, disk_memory::media, cache_for(how), {}) {}

  // The device's, and not the vector that it lies in.
  using memory_device<0, 0>::media;

  // memory_device::torn_blocks_fail(), with memory of its own. Called once, before the first cut.
  // Throws: std::bad_alloc.
  void torn_blocks_fail(std::uint32_t sector_blocks = 1) {
    disk_memory::health.assign(static_cast<std::size_t>(geometry().block_count),
                               block_health::sound);
    memory_device<0, 0>::torn_blocks_fail(disk_memory::health, sector_blocks);
  }

private:
  static std::size_t bytes_of(const simulated_options& options) {
    if (options.blocks > SIZE_MAX / 2 / std::max<std::size_t>(options.how.block_size, 1))
      raise<out_of_space>(errc::no_buffer_space);
    return static_cast<std::size_t>(options.blocks * options.how.block_size);
  }
  static std::vector<std::byte> checked(std::vector<std::byte>&& contents,
                                        const memory_options& how) {
    if (contents.empty() || how.block_size < 512 || !std::has_single_bit(how.block_size) ||
        contents.size() % how.block_size != 0)
      raise<invalid_argument>();
    return std::move(contents);
  }
  std::span<std::byte> cache_for(const memory_options& how) {
    if (how.volatile_cache)
      disk_memory::cache.resize(disk_memory::media.size());
    return disk_memory::cache;
  }
};

} // namespace vtr::block
