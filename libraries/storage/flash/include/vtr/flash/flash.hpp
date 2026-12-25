// Raw flash as a device a filesystem or a log is written over (decision 0218): the
// geometry, the checks every driver makes before a request reaches its part, and the
// flash::device concept. Flash is erased in large units and programmed in small ones, and
// cannot be overwritten in place, so it is no io::block_device.
//
// What a device promises:
// - An erased byte reads 0xFF. Each program unit is programmed at most once between two
//   erases of it; a second program leaves it unspecified. That a range reads 0xFF does not
//   show that it is erased: only a completed erase does.
// - A completed program or erase is durable; there is no flush. It means that the part
//   reported itself done and named no failure, not that the cells hold the data: a caller
//   that must know reads it back.
// - A program or erase that does not complete (canceled, failed, its awaiter destroyed,
//   the power lost) leaves its whole range unspecified: any value for each byte, not the
//   same at each read, until an erase of that range completes. Nothing else changes; a
//   power cut may be worse (the README's Known hazards).
// - Operations take turns on the part, by the piece (one page, or one erase command), in
//   the order they asked. Any number may wait. They have no order between them that a
//   caller may rely on, so an erase must not be in flight with anything that touches its
//   units, nor a program with a read or a program of the same bytes.
// - Every wait has a bound. An operation that passes it throws io_failure (timed_out); so
//   do the ones after it while the part does not answer, and once it does the device works
//   again.
#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>

namespace vtr::flash {

// A device's size and units, the same over the whole device.
struct geometry {
  std::uint64_t bytes = 0;        // a multiple of erase_unit
  std::uint32_t program_unit = 1; // bytes, a power of two that divides erase_unit
  std::uint32_t erase_unit = 0;   // bytes, a power of two
  // The page of the part, a power of two: a power cut during a program can damage all of the
  // page that it was writing in. 0: the device does not know it, or no more than the program's
  // own range is damaged.
  std::uint32_t page = 0;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::has_single_bit(program_unit) && std::has_single_bit(erase_unit) &&
           program_unit <= erase_unit && bytes != 0 && bytes % erase_unit == 0 &&
           (page == 0 || (std::has_single_bit(page) && page <= erase_unit));
  }
  friend bool operator==(const geometry&, const geometry&) = default;
};

// The checks before a request reaches the part. Each returns invalid_argument, which the
// device throws: a range that is empty, ends past the device (offset + bytes may wrap), or
// does not start and end on `unit`; a lease with no room for a read, or nothing to program.
constexpr std::expected<void, io::error> check_range(const geometry& size, std::uint64_t offset,
                                                     std::uint64_t bytes,
                                                     std::uint32_t unit) noexcept {
  if (bytes == 0 || offset >= size.bytes || bytes > size.bytes - offset || offset % unit != 0 ||
      bytes % unit != 0)
    return std::unexpected(io::error::invalid_argument);
  return {};
}
inline std::expected<void, io::error> check_read(const geometry& size, std::uint64_t offset,
                                                 std::uint32_t bytes,
                                                 const vtr::lease& into) noexcept {
  if (into.empty() || bytes > into.tailroom())
    return std::unexpected(io::error::invalid_argument);
  return check_range(size, offset, bytes, 1);
}
inline std::expected<void, io::error> check_program(const geometry& size, std::uint64_t offset,
                                                    const vtr::lease& data) noexcept {
  return check_range(size, offset, data.size(), size.program_unit);
}
constexpr std::expected<void, io::error> check_erase(const geometry& size, std::uint64_t offset,
                                                     std::uint64_t bytes) noexcept {
  return check_range(size, offset, bytes, size.erase_unit);
}

// What a device's operation returns: an awaiter of `R`, or a task of one.
template <class A, class R>
concept operation = io::awaiter_of<A, R> || requires(A started) {
  { std::move(started).operator co_await() } -> io::awaiter_of<R>;
};

// A raw flash device (the header comment has the promises). Offsets are bytes from the
// start of the device.
//  geometry(): the same for the device's life.
//  read(offset, bytes, lease, token): appends `bytes` bytes to the lease; any range.
//  program(offset, lease, token): programs the lease's active region: whole program units.
//  erase(offset, bytes, token): erases whole erase units.
// The lease is the device's until the operation completes, and comes back with every
// completion; a throw gives it back to where it came from.
// Values: the bytes moved; canceled (at once while the operation waits for its turn,
// between two pieces once it runs; a read's lease then holds what it held before);
// no_buffer_space when memory ran out.
// Throws: `invalid_argument` for what the checks above refuse; `io_failure` for the part,
// with timed_out for one that stays busy; `state_conflict` (read_only) for a program or
// erase of a part that is protected against writing.
template <class D>
concept device = requires(D& d, const D& cd, std::uint64_t offset, std::uint32_t bytes,
                          std::uint64_t range, vtr::lease l, io::cancel_token t) {
  { cd.geometry() } -> std::same_as<geometry>;
  { d.read(offset, bytes, std::move(l), t) } -> operation<io::completion<std::size_t>>;
  { d.program(offset, std::move(l), t) } -> operation<io::completion<std::size_t>>;
  { d.erase(offset, range, t) } -> operation<io::outcome<void>>;
};

} // namespace vtr::flash
