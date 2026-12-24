// Sweeps of power cuts over a file system's writes: each cut leaves the write it interrupts
// torn, some of its bytes old and some new, and a judge then looks at the disk with the power
// on again. A flush alone does not protect against this: a card may leave one sector half
// written, so a test that only loses or reorders whole sectors misses what a mix of two
// directory entries can say.
//
// `Disk` is the test's own: made from an image (std::vector<std::byte>) with a volatile
// cache, its `dev` a memory device (block/memory_device.hpp, or the legacy one). `work` gets
// the disk, mounts a volume on it, and returns at the first operation that fails. `judge`
// gets the same disk after the cut. Both run the same requests for the same image, or the
// writes counted are not the ones cut.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/block/memory_device.hpp>

namespace vtr::block::testing {

// Cuts the power during each write of `work`, `draws` times for each, with every fate that a
// write not flushed can have; returns the number of cuts.
template <class Disk, class Work, class Judge>
int cut_each_write(const std::vector<std::byte>& image, tear_shape shape, unsigned draws, Work work,
                   Judge judge) {
  for (unsigned write = 1, cuts = 0;; ++write)
    for (unsigned draw = 0; draw < draws; ++draw, ++cuts) {
      Disk disk(image);
      disk.dev.cut_power_after_writes(write, {.seed = draw * 1000ull + write, .shape = shape});
      work(disk);
      if (disk.dev.powered())
        return static_cast<int>(cuts); // it has fewer writes than that
      disk.dev.power_on();
      judge(disk);
    }
}

// Tears one of the last `of` writes of `work` (0: of all of them), in turn, `draws` times in
// all: every write not flushed yet lands in part. Returns the number of cuts, less than
// `draws` only when `work` ended without the write that was to be cut.
template <class Disk, class Work, class Judge>
unsigned tear_writes(const std::vector<std::byte>& image, tear_shape shape, unsigned draws,
                     std::uint64_t of, Work work, Judge judge) {
  Disk whole(image);
  work(whole);
  const std::uint64_t last = whole.dev.stats().writes;
  if (of == 0 || of > last)
    of = last;
  for (unsigned draw = 0; draw < draws; ++draw) {
    Disk disk(image);
    disk.dev.cut_power_after_writes(last - draw % of,
                                    {.seed = draw, .keep = false, .lose = false, .shape = shape});
    work(disk);
    if (disk.dev.powered())
      return draw;
    disk.dev.power_on();
    judge(disk);
  }
  return draws;
}

} // namespace vtr::block::testing
