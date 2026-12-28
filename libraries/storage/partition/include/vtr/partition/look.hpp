// One reader for all the questions about a disk that are answered by its blocks, one place after
// another (decision 0267): whether a volume is really there (whole_volume.hpp), whether another
// system has written its mark (foreign_marks.hpp), whether anything is written (find_data.hpp).
//
//   partition::search_for_mark marks(disk.geometry());
//   const auto looked = co_await partition::look(disk, scratch, marks);
//   if (looked && marks.found())
//     // somebody else's
//
// A question is a `search`: plain functions that say which blocks they want next and judge them. So
// a program that asks several has the code that reads once for each type of device, and the code
// that judges once in all.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

// The blocks that a search wants to see.
struct wanted_blocks {
  std::uint64_t first = 0;
  std::uint32_t count = 0; // 0: none, it has its answer
};

// A question about a disk. It is asked once: next() begins it, and look() goes on to its end.
class search {
public:
  search(const search&) = delete;
  search& operator=(const search&) = delete;

  // What it wants to see next. `read` holds the blocks that it wanted last, whole, and is empty the
  // first time; it may write into them. An answer is one only after a count of 0.
  virtual wanted_blocks next(std::span<std::byte> read) noexcept = 0;

protected:
  search() = default;
  ~search() = default;
};

// Reads for `what` until it has its answer. `scratch`: a lease whose capacity holds at least one
// block, and as much as `what` was told that it may ask for at once; it comes back through the
// reference, emptied.
//
// An error::io when a read failed, or when the disk has another size at the end than at the
// beginning, because another one was put in: then nothing is known, whatever `what` says. An
// exchange for one of the same size only the device can tell. error::too_short when `scratch` holds
// no block. A disk whose failed reads throw throws here too.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<void, error>> look(D& disk, vtr::lease& scratch,
                                                        search& what) {
  const std::uint32_t size = disk.geometry().block_size;
  const std::uint64_t blocks = disk.geometry().block_count;
  if (scratch.capacity() < size)
    co_return std::unexpected(error::too_short);
  scratch.clear();
  for (wanted_blocks at; at = what.next(scratch.bytes()), at.count != 0;) {
    scratch.clear();
    auto got = co_await disk.read_blocks(at.first, at.count, std::move(scratch));
    scratch = std::move(got.buffer);
    if (!got.status || scratch.bytes().size() != std::size_t{at.count} * size) {
      scratch.clear();
      co_return std::unexpected(error::io);
    }
  }
  scratch.clear();
  if (disk.geometry().block_count != blocks)
    co_return std::unexpected(error::io);
  co_return std::expected<void, error>{};
}

} // namespace vtr::partition
