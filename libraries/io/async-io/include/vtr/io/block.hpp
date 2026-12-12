// Block-device types shared by the block_device concept (concepts.hpp) and its
// implementations (decision 0051): the geometry a device reports, the write option, and
// the request checks every implementation makes before anything reaches its device.
#pragma once

#include <bit>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

struct block_geometry {
  std::uint32_t block_size = 512;        // bytes, a power of two >= 512
  std::uint64_t block_count = 0;         // addressable blocks: LBAs 0 .. block_count - 1
  std::uint32_t max_transfer_blocks = 1; // blocks one request may move, >= 1
  std::uint32_t buffer_alignment = 1;    // the data must start at a multiple of this
  std::uint32_t queue_depth = 1;         // requests that can be in flight at once, >= 1
  bool read_only = false;                // writes fail with unsupported
  bool volatile_cache = true;            // completed writes can be lost before a flush
  bool native_fua = false;               // fua costs no separate flush
};

// How a write ends (decision 0051).
//  none: durable only after a later flush completes.
//  fua: durable when this write completes (force unit access). A device without it
//    writes and then flushes, which also makes earlier completed writes durable.
enum class block_write : std::uint8_t { none, fua };

// Whether `g` is a geometry the contract allows.
constexpr bool valid_geometry(const block_geometry& g) noexcept {
  return g.block_size >= 512 && std::has_single_bit(g.block_size) && g.block_count > 0 &&
         g.max_transfer_blocks >= 1 && g.buffer_alignment >= 1 &&
         std::has_single_bit(g.buffer_alignment) && g.queue_depth >= 1;
}

// The checks before a request is submitted. `count` blocks at `lba`; `data` is where the
// transfer starts (the spare region for a read, the active region for a write).
// invalid_argument: count 0, past the end (overflow included), over the transfer limit,
// or misaligned. Written so the sum lba + count cannot wrap.
constexpr result<void> check_block_range(const block_geometry& g, std::uint64_t lba,
                                         std::uint64_t count) noexcept {
  if (count == 0 || count > g.max_transfer_blocks || lba >= g.block_count ||
      count > g.block_count - lba)
    return std::unexpected(error::invalid_argument);
  return {};
}

inline result<std::uint32_t> check_block_read(const block_geometry& g, std::uint64_t lba,
                                              std::uint32_t count, const vtr::lease& l) noexcept {
  if (auto r = check_block_range(g, lba, count); !r)
    return std::unexpected(r.error());
  const std::uint64_t bytes = std::uint64_t{count} * g.block_size;
  if (l.empty() || bytes > l.tailroom())
    return std::unexpected(error::invalid_argument);
  const auto addr = reinterpret_cast<std::uintptr_t>(l.spare().data());
  if (addr % g.buffer_alignment)
    return std::unexpected(error::invalid_argument);
  return static_cast<std::uint32_t>(bytes);
}

// For a write, the block count (the active region over the block size).
inline result<std::uint32_t> check_block_write(const block_geometry& g, std::uint64_t lba,
                                               const vtr::lease& l) noexcept {
  if (g.read_only)
    return std::unexpected(error::unsupported);
  if (l.empty() || l.size() == 0 || l.size() % g.block_size)
    return std::unexpected(error::invalid_argument);
  const std::uint32_t count = l.size() / g.block_size;
  if (auto r = check_block_range(g, lba, count); !r)
    return std::unexpected(r.error());
  const auto addr = reinterpret_cast<std::uintptr_t>(l.bytes().data());
  if (addr % g.buffer_alignment)
    return std::unexpected(error::invalid_argument);
  return count;
}

} // namespace vtr::io
