// What a file system with a small cache of sectors needs to move a run of them (neighbouring
// whole sectors) between the device and a caller's buffer in one request, past that cache:
// how long the run may be (run_sectors), the request (transfer), and what a write makes of
// the cached copies (run_written). The file system adds its own rule: which clusters are
// neighbours. The two plain functions are compiled once per kind of cache entry and the
// request once per device type, however many volume types a program has.
//
// The cache is the caller's: an array of cached_sector (sector_cache.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/block/sector_cache.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::block {

// What one request of a device may be.
struct transfer_limits {
  std::uint32_t sector_bytes = 512; // the device's block size
  std::uint32_t max_sectors = 1;    // the most blocks in a request
  std::uint32_t alignment = 1;      // of the buffer's address, in bytes
};

// Which way a request moves bytes: from the device (read) or to it.
enum class direction : std::uint8_t { read, write };

// The most sectors from `lba` on that one request may move to or from the start of `buffer`:
// its whole sectors, up to the device's limit; 0 when the device cannot take that address. A
// read also stops before the first dirty entry, whose bytes only the cache has (0 when that
// is `lba` itself).
template <class Kind>
[[nodiscard, gnu::noinline]] std::uint32_t
run_sectors(std::span<const cached_sector<Kind>> cache, const transfer_limits& limits,
            direction way, std::uint64_t lba, std::span<const std::byte> buffer) noexcept {
  if (reinterpret_cast<std::uintptr_t>(buffer.data()) % limits.alignment != 0)
    return 0;
  std::uint64_t most = buffer.size() / limits.sector_bytes;
  if (most > limits.max_sectors)
    most = limits.max_sectors;
  if (way == direction::read)
    for (const cached_sector<Kind>& e : cache)
      if (e.valid && e.dirty && e.lba - lba < most) // unsigned: one before `lba` is far past it
        most = e.lba - lba;
  return static_cast<std::uint32_t>(most);
}

// Call after a write of `count` sectors from `lba` on that went past the cache: the cached
// copies of them are old and go. When it failed (`written` false) the device holds any bytes
// there: a clean copy goes too, but a dirty one stays, still to be written.
template <class Kind>
[[gnu::noinline]] void run_written(std::span<cached_sector<Kind>> cache, std::uint64_t lba,
                                   std::uint32_t count, bool written) noexcept {
  for (cached_sector<Kind>& e : cache)
    if (e.lba - lba < count && (written || !e.dirty)) // unsigned, as above
      e.valid = e.dirty = e.unflushed = false;
}

// One request: `count` whole sectors from `lba` on, into or out of `bytes` (exactly as long),
// which the caller keeps alive and, for a write, unchanged until the result: whether the
// device did all of it. After a failure the sectors, or `bytes` for a read, hold any mix of
// old and new. Not cancellable. For a device that returns its failures (decision 0096).
template <io::block_device D>
task<bool> transfer(D& dev, direction way, std::uint64_t lba, std::uint32_t count,
                    std::span<std::byte> bytes) {
  vtr::lease lent = vtr::lease::borrow(bytes);
  if (way == direction::read) {
    auto r = co_await dev.read_blocks(lba, count, std::move(lent));
    co_return r.status.has_value();
  }
  lent.commit(static_cast<std::uint32_t>(bytes.size()));
  auto w = co_await dev.write_blocks(lba, std::move(lent));
  co_return w.status.has_value();
}

} // namespace vtr::block
