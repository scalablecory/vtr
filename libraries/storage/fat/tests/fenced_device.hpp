// A block device that counts every request reaching past `end` (the volume's last
// sector + 1) and passes the rest to the device under it. The tests and the fuzz target
// put a FAT volume on a larger disk and require the count to stay 0: a volume never
// reads or writes outside itself, whatever its image holds.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::fat::testing {

template <io::block_device D>
struct fenced_device {
  D& under;
  std::uint64_t end = ~std::uint64_t{0};
  std::uint64_t outside = 0; // requests that reached past `end`

  [[nodiscard]] io::block_geometry geometry() const noexcept { return under.geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                   io::cancel_token t = {}) noexcept {
    note(lba, count);
    return under.read_blocks(lba, count, std::move(l), t);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease l, io::cancel_token t = {},
                    io::block_write o = io::block_write::none) noexcept {
    const std::uint32_t bs = under.geometry().block_size;
    note(lba, static_cast<std::uint32_t>((l.size() + bs - 1) / bs));
    return under.write_blocks(lba, std::move(l), t, o);
  }
  auto flush(io::cancel_token t = {}) noexcept { return under.flush(t); }

private:
  void note(std::uint64_t lba, std::uint32_t count) noexcept {
    if (lba >= end || count > end - lba)
      ++outside;
  }
};

} // namespace vtr::fat::testing
