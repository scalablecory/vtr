// An installer writes a new system over the old one. Whenever the power goes, the computer must
// not start from half of one.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/block/at_every_cut.hpp>
#include <vtr/block/read_write.hpp>

namespace block = vtr::block;

// A computer starts from a disk whose first block says so. So that block goes first and comes last.
vtr::task<void> install(vtr::io::block_device auto& disk, std::span<const std::byte> system) {
  const std::size_t size = disk.geometry().block_size;
  co_await block::write(disk, 0, std::vector<std::byte>(size));
  co_await block::flush(disk);
  co_await block::write(disk, 1, system.subspan(size));
  co_await block::flush(disk);
  co_await block::write(disk, 0, system.first(size));
  co_await block::flush(disk); // when it returns, the power may go
}

// Whether a computer finds the old system, the new one, or none that starts.
vtr::task<bool> is_right(vtr::io::block_device auto& disk, std::span<const std::byte> old_one,
                         std::span<const std::byte> new_one, bool was_done) {
  std::vector<std::byte> now(new_one.size());
  co_await block::read(disk, 0, now);
  const std::size_t first = disk.geometry().block_size;
  const auto starts = [&](std::span<const std::byte> system) {
    return std::ranges::equal(std::span(now).first(first), system.first(first));
  };
  if (was_done || starts(new_one))
    co_return std::ranges::equal(now, new_one);
  co_return !starts(old_one) || std::ranges::equal(now, old_one);
}

int main() {
  const std::vector<std::byte> old_one(8 * 512, std::byte{0x17}), new_one(8 * 512, std::byte{0x42});
  const auto tried = block::at_every_cut(
      old_one, [&](auto& disk) { return install(disk, new_one); },
      [&](auto& disk, bool was_done) { return is_right(disk, old_one, new_one, was_done); });
  std::printf("%llu writes, %llu power cuts, %llu times wrong\n",
              static_cast<unsigned long long>(tried.writes),
              static_cast<unsigned long long>(tried.cuts),
              static_cast<unsigned long long>(tried.wrong));
  return tried.ok() ? 0 : 1;
}
