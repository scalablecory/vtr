// Reads a text file from the first FAT partition of an NVMe drive. The drive is a register model,
// and `prepare` puts the partition and the file on it.
#include "nvme_bench.hpp"

#include <array>
#include <cstdio>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/nvme/legacy.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

namespace {

// guide: file
namespace fat = vtr::fat;
using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;
using part_type = vtr::block::slice<driver>;

// Prints a file of at most 4096 bytes. `sectors` has room for eight blocks, on an address that is
// a multiple of 4. Whatever fails, a missing file or the drive, throws std::bad_expected_access;
// the code behind it is in its error().
vtr::task<void> print_file(driver& disk, std::string_view path, std::span<std::byte> sectors) {
  vtr::lease block = vtr::lease::borrow(sectors);
  const auto table = (co_await vtr::partition::read_table(disk, block)).value();
  for (const auto& found : table.partitions()) {
    part_type part(disk, found.first, found.count);
    fat::volume<part_type> volume;
    const auto mounted = co_await volume.mount(part, sectors, {.read_only = true});
    if (!mounted && mounted.error() == fat::error::not_fat)
      continue; // another file system
    mounted.value();

    fat::file file = (co_await volume.open(path)).value();
    alignas(4) std::array<std::byte, 4096> text;
    const auto [size, bytes] = co_await volume.read(file, 0, vtr::lease::borrow(text));
    std::fwrite(bytes.bytes().data(), 1, size.value(), stdout);
    co_return;
  }
  std::puts("no FAT partition");
}
// guide: end

vtr::task<void> prepare(driver& disk, std::span<std::byte> sectors) {
  part_type part(disk, 2048, 65536);
  (co_await fat::format(part, sectors, {.label = "BOOT"})).value();
  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  fat::file file = (co_await volume.open("/settings.txt", {.create = true})).value();
  constexpr std::string_view text = "language=en\nscreen=1920x1080\n";
  alignas(4) static std::array<std::byte, text.size()> bytes;
  std::ranges::copy(std::as_bytes(std::span(text)), bytes.begin());
  vtr::lease lent = vtr::lease::borrow(bytes);
  lent.commit(bytes.size());
  (co_await volume.write(file, 0, std::move(lent))).first.value();
  (co_await volume.unmount()).value();
}

vtr::task<void> look(driver& disk) {
  alignas(4) static std::array<std::byte, std::size_t{8} * 512> sectors;
  try {
    co_await prepare(disk, sectors);
    co_await print_file(disk, "/settings.txt", sectors);
  } catch (const std::exception& failed) {
    std::printf("no file: %s\n", failed.what());
  }
}

} // namespace

int main() {
  namespace pt = vtr::partition;
  drive chip({.blocks = 131072});
  const std::array<pt::gpt_spec, 1> parts{
      {{pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"), 2048,
        67583, 0, "boot"}}};
  const auto disk = pt::guid::parse("00000000-0000-0000-0000-0000000000AB");
  if (!pt::build_gpt(chip.media(), 512, disk, parts))
    return 1;

  bench<driver> on{.chip = chip};
  if (!on.start())
    return 1;
  on.run(look(on.disk));
}
