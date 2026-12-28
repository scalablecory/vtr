// A block device seen through a window of another: blocks [first, first + count) of the
// inner device, renumbered from 0 (a partition). Requests are forwarded with the offset
// added; a request that leaves the window is forwarded with an LBA the inner device
// refuses (past its end), so it fails exactly as the inner device fails one past its own
// end: a converted device (decision 0096) throws invalid_argument (invalid_argument) with
// the lease released, a legacy one returns the code with the lease. Everything else
// (alignment, transfer limit, queue, flush, FUA, cancellation, completion, what throws and
// what stays a value) is the inner device's: a flush of a slice flushes the whole device.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::block {

template <io::block_device D>
class slice {
public:
  // Whether nobody can put another medium in (vtr/drive/drive.hpp): as the inner device says.
  static constexpr bool medium_stays = requires { requires D::medium_stays; };

  // [first, first + count) must lie within the inner device, or it panics: slice_of() throws.
  slice(D& inner, std::uint64_t first, std::uint64_t count) noexcept
      : inner_(&inner), first_(first), count_(count) {
    const std::uint64_t total = inner.geometry().block_count;
    VTR_ASSERT(count > 0 && first < total && count <= total - first);
  }

  [[nodiscard]] io::block_geometry geometry() const noexcept {
    io::block_geometry g = inner_->geometry();
    g.block_count = count_;
    return g;
  }
  [[nodiscard]] std::uint64_t first() const noexcept { return first_; }
  [[nodiscard]] D& inner() const noexcept { return *inner_; }

  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                   io::cancel_token t = {}) noexcept {
    return inner_->read_blocks(translate(lba, count), count, std::move(l), t);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease l, io::cancel_token t = {},
                    io::block_write o = io::block_write::none) noexcept {
    const std::uint32_t bs = inner_->geometry().block_size;
    const std::uint64_t count = l.size() / bs;
    return inner_->write_blocks(translate(lba, count == 0 ? 1 : count), std::move(l), t, o);
  }
  auto flush(io::cancel_token t = {}) noexcept { return inner_->flush(t); }

private:
  // The inner LBA, or one past every device's end for a request that leaves the window.
  [[nodiscard]] std::uint64_t translate(std::uint64_t lba, std::uint64_t count) const noexcept {
    if (lba >= count_ || count > count_ - lba)
      return ~std::uint64_t{0};
    return first_ + lba;
  }
  D* inner_;
  std::uint64_t first_, count_;
};

// The `count` blocks of `disk` from `first` on as a disk of its own, for a program to whom somebody
// has said where. `disk` outlives it. Throws: `invalid_argument` (out_of_range) when there is no
// block, or the disk does not have all of them.
template <io::block_device D>
[[nodiscard]] slice<D> slice_of(D& disk, std::uint64_t first, std::uint64_t count) {
  const std::uint64_t all = disk.geometry().block_count;
  if (count == 0 || first >= all || count > all - first)
    vtr::raise<vtr::invalid_argument>(errc::out_of_range);
  return slice<D>(disk, first, count);
}

} // namespace vtr::block
