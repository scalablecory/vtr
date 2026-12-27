// A block device that counts every request reaching past `end` (a volume's last sector + 1)
// and passes the rest to the device under it. A file system's tests and fuzz target put its
// volume on a larger disk and require the count to stay 0: a volume never reads or writes
// outside itself, whatever its image holds.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::block::testing {

// The device: an aggregate over `under`, which must outlive it.
template <io::block_device D>
struct fenced_device {
  static constexpr bool medium_stays = requires { requires D::medium_stays; };
  D& under;
  std::uint64_t end = ~std::uint64_t{0};
  std::uint64_t outside = 0; // requests that reached past `end`

  [[nodiscard]] io::block_geometry geometry() const noexcept { return under.geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   io::cancel_token stop = {}) noexcept {
    note(lba, count);
    return under.read_blocks(lba, count, std::move(buffer), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) noexcept {
    const std::uint32_t bs = under.geometry().block_size;
    note(lba, static_cast<std::uint32_t>((data.size() + bs - 1) / bs));
    return under.write_blocks(lba, std::move(data), stop, how);
  }
  auto flush(io::cancel_token stop = {}) noexcept { return under.flush(stop); }

private:
  void note(std::uint64_t lba, std::uint32_t count) noexcept {
    if (lba >= end || count > end - lba)
      ++outside;
  }
};

} // namespace vtr::block::testing
