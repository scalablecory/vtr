// Whether a disk or a partition is blank, for a program that is about to write over one that nobody
// has said anything about (decision 0267):
//
//   const auto found = co_await partition::find_data(disk, scratch);
//   if (found && found->what == partition::data_search::blank)
//     co_await format(disk);
//
// It knows no file system. A block is blank when all of it is 00h or all of it is FFh, as erased
// flash is, and one other byte is data: so what nobody here has heard of is found as well as what
// everybody knows. Any doubt is data.
//
// It looks at the first 16 MiB and the last 2 MiB, whole: there are the tables, the beginning of
// nearly every first partition, and what a RAID or ZFS writes at a disk's end. Of the rest it reads
// 128 KiB at each power of two and at 128 places that are spread evenly. **Data that lies only
// between these places is not seen.** A disk of up to 34 MiB is read whole.
//
// That is at most 39 MiB, on a disk of any size: half a second at 90 MB/s, and 15 s on a card that
// gives 2.5 MB/s over SPI. It stops at the first data, so only a blank disk takes so long.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/crc32.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

// The answer of find_data().
struct data_search {
  // What it can say of the places that it looks at.
  enum answer : std::uint8_t {
    blank,   // nothing at the places that were looked at
    data,    // something, in `block`
    stopped, // `stop` was requested first: nothing is known
  };
  answer what = stopped;
  std::uint64_t block = 0; // the first with data, of those that were looked at
};

namespace detail {

constexpr bool is_blank(std::span<const std::byte> block) noexcept {
  return (block[0] == std::byte{0} || block[0] == std::byte{0xff}) &&
         std::memcmp(block.data(), block.data() + 1, block.size() - 1) == 0;
}

// Whether the block is a sound first block of a GPT that has no partition: a table and no data.
constexpr bool is_empty_gpt(std::span<const std::byte> block, std::uint64_t lba,
                            std::uint64_t disk_blocks) noexcept {
  const auto header = parse_gpt_header(block, lba, disk_blocks);
  if (!header)
    return false;
  constexpr std::byte none[128]{};
  std::uint32_t sum = crc32_init;
  for (std::uint64_t left = header->entry_bytes(); left != 0; left -= sizeof none)
    sum = crc32_update(sum, none); // an entry is 128 bytes or a multiple of it
  return crc32_final(sum) == header->entries_crc;
}

struct block_range {
  std::uint64_t first = 0, end = 0;
};

// The places of find_data(), by their number, on a disk of so many blocks; some are empty.
inline constexpr unsigned data_places = 2 + 64 + 128;
constexpr block_range data_place(unsigned number, const io::block_geometry& shape) noexcept {
  const std::uint64_t mib = std::max<std::uint64_t>((1u << 20) / shape.block_size, 1);
  const std::uint64_t head = 16 * mib, tail = 2 * mib, all = shape.block_count;
  if (all <= head + tail + 16 * mib) // the other places would be as much
    return number == 0 ? block_range{0, all} : block_range{};
  if (number == 0)
    return {0, head};
  if (number == 1)
    return {all - tail, all};
  number -= 2;
  std::uint64_t at = 0;
  if (number < 64) { // from 16 MiB on, the first that the head has not
    if (number >= 40 || (head << number) >= all)
      return {};
    at = head << number;
  } else {
    at = all / 128 * (number - 64) / mib * mib; // partitions begin at whole MiB
  }
  if (at < head || at >= all - tail)
    return {};
  return {at, std::min(at + std::max<std::uint64_t>(mib / 8, 1), all - tail)};
}

} // namespace detail

// See the top of this file. `scratch`: a lease whose capacity holds at least one block; it reads as
// much at once as that and the disk allow, 64 KiB make it fast. It comes back through the
// reference, emptied. `from`: blocks before it are not looked at, for a caller that has judged
// block 0. The first blocks of a sound GPT without partitions are no data. `stop` ends it before
// the next read.
//
// An error::io when a read failed, and then nothing is known: a disk that cannot be read is not
// blank. error::too_short when `scratch` holds no block. A disk whose failed reads throw throws
// here too.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<data_search, error>>
find_data(D& disk, vtr::lease& scratch, std::uint64_t from = 0, io::cancel_token stop = {}) {
  const io::block_geometry shape = disk.geometry();
  if (shape.block_count == 0)
    co_return std::unexpected(error::io);
  const std::size_t size = shape.block_size;
  const std::uint64_t at_once =
      std::min<std::uint64_t>(scratch.capacity() / size, shape.max_transfer_blocks);
  if (at_once == 0)
    co_return std::unexpected(error::too_short);
  for (unsigned number = 0; number < detail::data_places; ++number) {
    const detail::block_range place = detail::data_place(number, shape);
    for (std::uint64_t at = std::max(place.first, from); at < place.end;) {
      scratch.clear();
      if (stop.requested())
        co_return data_search{};
      const auto count =
          static_cast<std::uint32_t>(std::min<std::uint64_t>(at_once, place.end - at));
      auto got = co_await disk.read_blocks(at, count, std::move(scratch));
      scratch = std::move(got.buffer);
      const std::span<const std::byte> bytes = scratch.bytes();
      if (!got.status || bytes.size() != count * size) {
        scratch.clear();
        co_return std::unexpected(error::io);
      }
      for (std::uint32_t i = 0; i < count; ++i) {
        const auto block = bytes.subspan(i * size, size);
        const std::uint64_t lba = at + i;
        if (detail::is_blank(block) || ((lba == 1 || lba == shape.block_count - 1) &&
                                        detail::is_empty_gpt(block, lba, shape.block_count)))
          continue;
        scratch.clear();
        co_return data_search{.what = data_search::data, .block = lba};
      }
      at += count;
    }
  }
  scratch.clear();
  co_return data_search{.what = data_search::blank};
}

} // namespace vtr::partition
