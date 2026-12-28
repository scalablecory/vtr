// How the calls of ../disk.hpp read a disk: through copied_disk, which gives the disk pages of its
// own in place of the buffers that this library's readers lend, and answers with codes, as they
// want; and the bodies of open(), read_table() and identify().
#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/block/read_write.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/partition/disk.hpp> // IWYU pragma: keep

namespace vtr::partition::detail {

// `inner` as a disk whose failures are codes and whose requests never have the caller's memory: a
// lease that borrows a frame's bytes may go in, and the task may be destroyed. It remembers what
// failed last, for whoever has to say it.
template <io::block_device D>
class copied_disk {
public:
  using done = io::completion<std::size_t>;

  explicit copied_disk(D& inner) noexcept : inner_(&inner) {}

  [[nodiscard]] io::block_geometry geometry() const noexcept { return inner_->geometry(); }
  task_awaiter<done> read_blocks(std::uint64_t first, std::uint32_t count, lease buffer,
                                 io::cancel_token = {}) {
    return task_awaiter<done>(read(first, count, std::move(buffer)));
  }
  task_awaiter<done> write_blocks(std::uint64_t first, lease data, io::cancel_token = {},
                                  io::block_write = io::block_write::none) {
    return task_awaiter<done>(write(first, std::move(data)));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token = {}) {
    return task_awaiter<io::outcome<void>>(flush_it());
  }

  // From now on a block before `end` that cannot be read, twice, reads as zeros: for whoever has
  // the right to write over it, and knows that a power cut can have left it so.
  void take_unreadable_for_blank(std::uint64_t end) noexcept { blank_before_ = end; }

  // Whether an answer rests on a block that could not be read. A loose contact looks the same, so
  // whoever writes by it asks again first.
  [[nodiscard]] bool has_forgiven() const noexcept { return has_forgiven_; }
  void forgive() noexcept { has_forgiven_ = true; }

  // Whether the last failure was a block that the disk could not read, and not a disk that is gone.
  [[nodiscard]] bool failed_at_a_block() const noexcept { return why_ == errc::io_failure; }

  // For a reader that gave error::io. Throws: what the disk threw, as far as its code says it.
  [[noreturn]] void raise_failure() const { io::raise_block_failure(why_); }
  // For the answer `why` of one of this library's readers.
  [[noreturn]] void raise_error(error why) const {
    if (why == error::io)
      raise_failure();
    raise<malformed_data>(why);
  }

private:
  task<done> read(std::uint64_t first, std::uint32_t count, lease buffer) {
    const std::uint32_t size = geometry().block_size;
    const std::size_t bytes = std::size_t{count} * size;
    const std::span<std::byte> out = buffer.append(bytes);
    // All at once, and when that fails and may be forgiven, each block by itself.
    std::uint32_t at = 0, piece = count;
    bool good = false, alone = false;
    do {
      const auto part = out.subspan(std::size_t{at} * size, std::size_t{piece} * size);
      good = co_await works(block::read(*inner_, first + at, part));
      if (!good) {
        if (!failed_at_a_block() || first + at >= blank_before_)
          break;
        if (!std::exchange(alone, true)) {
          piece = 1;
          continue;
        }
        std::ranges::fill(part, std::byte{0});
        forgive();
        good = true;
      }
      at += piece;
    } while (at < count);
    if (!good) {
      buffer.clear();
      co_return done{std::unexpected(why_), std::move(buffer)};
    }
    co_return done{bytes, std::move(buffer)};
  }
  task<done> write(std::uint64_t first, lease data) {
    const std::size_t bytes = data.size();
    const bool good = co_await works(block::write(*inner_, first, data.bytes()));
    if (!good)
      co_return done{std::unexpected(why_), std::move(data)};
    co_return done{bytes, std::move(data)};
  }
  task<io::outcome<void>> flush_it() {
    const bool good = co_await works(block::flush(*inner_));
    if (!good)
      co_return std::unexpected(why_);
    co_return io::outcome<void>{};
  }
  task<bool> works(task<void> request) {
    try {
      co_await std::move(request);
      co_return true;
    } catch (const failure& caught) {
      why_ = caught.code();
    }
    co_return false;
  }

  D* inner_;
  errc why_ = errc::io_failure;
  std::uint64_t blank_before_ = 0; // take_unreadable_for_blank()
  bool has_forgiven_ = false;      // forgive()
};

// Whether a request says that the device has no medium, or lost it: then find_medium() may help.
constexpr bool says_no_medium(errc why) noexcept {
  return why == errc::not_connected || why == errc::not_found || why == errc::closed;
}

// Lets a device that has no medium yet look for one, also one that knows a card's size and could
// not start it. A partition of the medium before then writes to the new one: disk.hpp says so.
// Throws: `io_failure` with its code when there is none, and what the device throws.
template <io::block_device D>
[[gnu::noinline]] task<void> have_medium(D& disk) {
  if constexpr (requires {
                  { disk.find_medium(io::cancel_token{}) } -> std::same_as<task<io::result<void>>>;
                }) {
    bool is_there = disk.geometry().block_count != 0;
    if (is_there) {
      copied_disk<D> copied(disk);
      lease page = block::take_pages(disk.geometry(), disk.geometry().block_size);
      const auto first = co_await copied.read_blocks(0, 1, std::move(page));
      is_there = first.status || !says_no_medium(first.status.error());
    }
    if (!is_there) {
      const auto found = co_await disk.find_medium(io::cancel_token{});
      if (!found)
        io::raise_block_failure(found.error());
    }
  }
  if (disk.geometry().block_count == 0)
    raise<io_failure>(errc::not_connected);
}

// The bytes that a drive may lose together when the power goes within a write: one sector of it,
// also where it reports smaller blocks.
inline constexpr std::uint32_t largest_sector = 4096;

// What stands in the way of using this table as a whole one, as a program that writes to its
// partitions does.
constexpr std::optional<disk_error> first_copy_fault(copy_state first) noexcept {
  switch (first) {
  case copy_state::damaged:
    return disk_error::first_copy_damaged;
  case copy_state::unreadable:
    return disk_error::first_copy_unreadable;
  default:
    return std::nullopt;
  }
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <std::size_t MaxPartitions, io::block_device D>
task<table<MaxPartitions>> read_table(D& disk) {
  co_await detail::have_medium(disk);
  detail::copied_disk<D> copied(disk);
  lease scratch = block::take_pages(disk.geometry(), disk.geometry().block_size);
  auto found = co_await read_table<MaxPartitions>(copied, scratch);
  if (!found)
    copied.raise_error(found.error());
  co_return std::move(*found);
}

template <io::block_device D>
task<contents> identify(D& disk) {
  co_await detail::have_medium(disk);
  detail::copied_disk<D> copied(disk);
  lease scratch = block::take_pages(disk.geometry(), disk.geometry().block_size);
  const auto what = co_await identify(copied, scratch);
  if (!what)
    copied.raise_error(what.error());
  co_return *what;
}

template <io::block_device D>
task<block::slice<D>> open(D& disk, std::string_view name) {
  const table<most_partitions> found = co_await read_table(disk);
  if (found.k == kind::none)
    raise<state_conflict>(disk_error::no_table);
  if (found.k == kind::mbr)
    raise<state_conflict>(disk_error::no_names);
  if (const auto fault = detail::first_copy_fault(found.primary)) {
    if (*fault == disk_error::first_copy_damaged)
      raise<malformed_data>(*fault);
    raise<io_failure>(*fault);
  }
  // One of those that are not here could have the name too, and nobody would know.
  if (found.dropped != 0)
    raise<state_conflict>(disk_error::too_many);
  const std::optional<partition_info> part = found.find(name);
  if (!part)
    raise<state_conflict>(disk_error::no_partition);
  const auto has_it = [&](const partition_info& one) {
    return detail::same_name(one.name, part->name);
  };
  if (std::ranges::count_if(found.partitions(), has_it) != 1)
    raise<state_conflict>(disk_error::same_names);
  co_return part->on(disk);
}

} // namespace vtr::partition
