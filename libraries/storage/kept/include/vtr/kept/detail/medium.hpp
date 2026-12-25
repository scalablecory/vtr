// The two kinds of medium under a place, each as two areas of one copy: blocks, which can be
// written over, and flash, which is erased first and programmed once. Every failure of the
// device leaves these functions as an exception, the ones that it returns as values too.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/kept/error.hpp>

namespace vtr::kept::detail {

constexpr std::uint64_t round_up(std::uint64_t n, std::uint64_t unit) noexcept {
  return (n + unit - 1) / unit * unit;
}

// The largest sector that a disk has behind smaller blocks. A cut can damage all of the one that
// was being written, so nothing shares one with a copy or with its mark.
inline constexpr std::uint32_t sector_bytes = 4096;

// Two areas, one behind the other, from block `at` on. Each has `room` bytes for a copy, rounded
// up to whole sectors, and a sector for its mark.
template <io::block_device D>
class block_medium {
public:
  static constexpr bool is_flash = false;
  block_medium(D& disk, std::uint64_t at, std::uint32_t room) noexcept
      : disk_(&disk), at_(at), room_(room) {}

  // The smallest piece that is written; reads are whole ones of it too.
  [[nodiscard]] std::uint32_t unit() const noexcept { return disk_->geometry().block_size; }
  // Of an area, without the mark behind it.
  [[nodiscard]] std::uint64_t copy_bytes() const noexcept { return round_up(room_, sector()); }
  [[nodiscard]] std::uint64_t area_bytes() const noexcept { return copy_bytes() + sector(); }
  // Why the place cannot be used on this disk, one that is not open among them.
  [[nodiscard]] std::optional<error> refusal() const noexcept {
    const std::uint64_t blocks = disk_->geometry().block_count, both = 2 * area_bytes() / unit();
    if (both > blocks || at_ > blocks - both)
      return error::no_room;
    if (at_ % (sector() / unit()) != 0)
      return error::not_aligned;
    return std::nullopt;
  }

  // Appends `bytes` bytes of the area, from its byte `from` on, to `into`.
  task<void> read(unsigned area, std::uint64_t from, std::uint32_t bytes, lease& into) {
    while (bytes != 0) {
      const std::uint32_t blocks = std::min(bytes / unit(), disk_->geometry().max_transfer_blocks);
      auto done = co_await disk_->read_blocks(block(area, from), blocks, std::move(into), {});
      if (!done.status)
        io::raise_block_failure(done.status.error());
      into = std::move(done.buffer);
      from += std::uint64_t{blocks} * unit();
      bytes -= blocks * unit();
    }
  }
  // Writes the bytes of `data`, and gives it back whole. Not safe before flush() returns.
  task<void> write(unsigned area, std::uint64_t from, lease& data) {
    const std::uint32_t start = data.offset(), all = data.size();
    for (std::uint32_t written = 0; written < all;) {
      const std::uint32_t most = std::min(disk_->geometry().max_transfer_blocks, all / unit());
      const std::uint32_t bytes = std::min(all - written, most * unit());
      data.set_region(start + written, bytes);
      auto done = co_await disk_->write_blocks(block(area, from + written), std::move(data), {});
      if (!done.status)
        io::raise_block_failure(done.status.error());
      data = std::move(done.buffer);
      written += bytes;
    }
    data.set_region(start, all);
  }
  task<void> flush() {
    const auto done = co_await disk_->flush({});
    if (!done)
      io::raise_block_failure(done.error());
  }

private:
  [[nodiscard]] std::uint32_t sector() const noexcept { return std::max(sector_bytes, unit()); }
  [[nodiscard]] std::uint64_t block(unsigned area, std::uint64_t from) const noexcept {
    return at_ + (area * area_bytes() + from) / unit();
  }

  D* disk_;
  std::uint64_t at_;
  std::uint32_t room_;
};

// Two erase units, from unit `at` on.
template <flash::device D>
class flash_medium {
public:
  static constexpr bool is_flash = true;
  flash_medium(D& chip, std::uint64_t at, std::uint32_t page) noexcept
      : chip_(&chip), at_(at), page_(page) {}

  // What a power cut during a program may damage beside what was being programmed.
  [[nodiscard]] std::uint32_t page() const noexcept { return page_; }
  [[nodiscard]] std::uint32_t unit() const noexcept { return chip_->geometry().program_unit; }
  [[nodiscard]] std::uint64_t area_bytes() const noexcept { return chip_->geometry().erase_unit; }
  // Why the place cannot be used on this chip, one that is not open among them.
  [[nodiscard]] std::optional<error> refusal() const noexcept {
    const flash::geometry size = chip_->geometry();
    if (!size.valid() || page_ > size.erase_unit)
      return error::no_room;
    const std::uint64_t units = size.bytes / size.erase_unit;
    if (units < 2 || at_ > units - 2)
      return error::no_room;
    if (page_ < size.page)
      return error::small_page;
    return std::nullopt;
  }

  task<void> read(unsigned area, std::uint64_t from, std::uint32_t bytes, lease& into) {
    auto done = co_await chip_->read(start(area) + from, bytes, std::move(into));
    if (!done.status)
      io::raise_block_failure(done.status.error());
    into = std::move(done.buffer);
  }
  // Programs the bytes of `data`, whole program units. Safe once it returns.
  task<void> write(unsigned area, std::uint64_t from, lease& data) {
    auto done = co_await chip_->program(start(area) + from, std::move(data));
    if (!done.status)
      io::raise_block_failure(done.status.error());
    data = std::move(done.buffer);
  }
  task<void> erase(unsigned area) {
    const auto done = co_await chip_->erase(start(area), area_bytes());
    if (!done)
      io::raise_block_failure(done.error());
  }

private:
  [[nodiscard]] std::uint64_t start(unsigned area) const noexcept {
    return (at_ + area) * area_bytes();
  }

  D* chip_;
  std::uint64_t at_;
  std::uint32_t page_;
};

} // namespace vtr::kept::detail
