// Block-device types shared by the block_device concept (concepts.hpp) and its
// implementations (decision 0051): the geometry a device reports, the write option, the
// request checks every implementation makes before anything reaches its device, and how a
// block device's failures throw (decision 0096).
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

struct block_geometry {
  std::uint32_t block_size = 512;        // bytes, a power of two >= 512
  std::uint64_t block_count = 0;         // addressable blocks: LBAs 0 .. block_count - 1
  std::uint32_t max_transfer_blocks = 1; // blocks one request may move, >= 1
  std::uint32_t buffer_alignment = 1;    // the data must start at a multiple of this
  std::uint32_t queue_depth = 1;         // requests that can be in flight at once, >= 1
  bool read_only = false;                // writes throw state_conflict (read_only)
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
// transfer starts (the spare region for a read, the active region for a write). Each
// returns the code its operation's awaiter raises (raise_block_failure), not a value: the
// checks run while the request is submitted, inside an awaiter's noexcept await_suspend,
// where a throw would terminate.
// invalid_argument: count 0, past the end (overflow included), over the transfer limit,
// or misaligned; read_only: a write to a read-only device. Written so the sum lba + count
// cannot wrap.
constexpr std::expected<void, error> check_block_range(const block_geometry& g, std::uint64_t lba,
                                                       std::uint64_t count) noexcept {
  if (count == 0 || count > g.max_transfer_blocks || lba >= g.block_count ||
      count > g.block_count - lba)
    return std::unexpected(error::invalid_argument);
  return {};
}

inline std::expected<std::uint32_t, error> check_block_read(const block_geometry& g,
                                                            std::uint64_t lba, std::uint32_t count,
                                                            const vtr::lease& l) noexcept {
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
inline std::expected<std::uint32_t, error>
check_block_write(const block_geometry& g, std::uint64_t lba, const vtr::lease& l) noexcept {
  if (g.read_only)
    return std::unexpected(error::read_only);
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

// Throws the kind a block device's failure is (concepts.hpp's block_device: decision 0096
// item 10's kinds, read for a device). A request the device's state refuses (closed,
// read_only) and one it cannot take (invalid_argument, unsupported, out_of_range) keep
// raise_failure's kinds, and so does a full backing file (no_space). Every other code is
// the device failing: a medium or transfer error, a command that timed out, a card that
// went away (not_connected); each throws io_failure with its code, where raise_failure
// would give a timeout connection_failure and a missing card state_conflict.
// Throws: `state_conflict` (closed, read_only), `invalid_argument` (invalid_argument,
// unsupported, out_of_range), `out_of_space` (no_space, no_buffer_space), `state_conflict`
// (canceled: an operation canceled by someone else, item 16); `io_failure` with the code
// for every other one.
[[noreturn, gnu::cold, gnu::noinline]] inline void raise_block_failure(error code) {
  switch (code) {
  case error::closed:
  case error::read_only:
  case error::invalid_argument:
  case error::unsupported:
  case error::out_of_range:
  case error::no_space:
  case error::no_buffer_space:
  case error::canceled:
    raise_failure(code);
  default:
    vtr::raise<vtr::io_failure>(code);
  }
}

// The part of a block device's slot_awaiter policy (slot_awaiter.hpp) that makes its
// operations throw (decision 0096): no code besides canceled and no_buffer_space is a value
// (is_outcome), and the rest throw through raise_block_failure. A device's policies derive
// from it.
struct block_failures {
  static constexpr bool outcome(error) noexcept { return false; }
  [[noreturn]] static void raise(error code) { raise_block_failure(code); }
};

// A failed request of a block device whose operations are tasks, not slot awaiters
// (sd::card): `code` as the completion if it is a value (is_outcome), with `buffer` back.
// Throws: what raise_block_failure throws for any other code, `buffer` released first.
inline completion<std::size_t> block_failed(error code, vtr::lease buffer) {
  return raise_failures(completion<std::size_t>{std::unexpected(code), std::move(buffer)},
                        &is_outcome, &raise_block_failure);
}
// The same for a flush: `code` if it is a value. Throws: as above.
inline outcome<void> block_failed(error code) {
  return raise_failures(outcome<void>{std::unexpected(code)}, &is_outcome, &raise_block_failure);
}

} // namespace vtr::io
