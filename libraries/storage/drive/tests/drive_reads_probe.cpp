// A program that only reads what is on a card, for drive_reads_footprint: its object has none of
// the code that makes, writes, cuts, removes or repairs. Nothing runs it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>

namespace {

vtr::task<std::uint64_t> look(auto& drive) {
  std::array<std::byte, 64> memory;
  if (!co_await drive.holds("/settings.txt"))
    co_return 0;
  const auto settings = co_await drive.load("/settings.txt", memory);
  const auto part = co_await drive.read("/film", 1000, memory);
  const auto files = co_await drive.list("/");
  co_return files.size() + (settings ? settings->size() : 0) + (part ? part->size() : 0) +
      co_await drive.free_bytes();
}

} // namespace

vtr::task<std::uint64_t> read_only_program(vtr::block::memory_device<>& disk) {
  vtr::fat::drive fat(disk, {.ours = "/settings.txt"});
  vtr::exfat::drive exfat(disk);
  const std::uint64_t one = co_await look(fat);
  co_return one + co_await look(exfat);
}
