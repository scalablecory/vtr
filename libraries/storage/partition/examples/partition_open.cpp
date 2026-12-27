// A device keeps its settings in a partition called "settings". It finds that by its name, and
// from then on it cannot write anywhere else on the disk.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

namespace partition = vtr::partition;
using disk_type = vtr::block::legacy::memory_device<>;
using part_type = vtr::block::slice<disk_type>;

// guide: find
bool is_called(const partition::partition_info& part, std::u16string_view name) {
  const auto end = std::ranges::find(part.name, u'\0'); // a name of 36 letters has none
  return std::u16string_view(part.name.begin(), end) == name;
}

// Nothing when no partition of the table has that name, or more than one. Throws
// std::bad_expected_access when the table cannot be read, and std::runtime_error when there is
// none or a part of it is not seen: the partition may be there all the same.
vtr::task<std::optional<part_type>> find(disk_type& disk, std::u16string_view name) {
  std::vector<std::byte> memory(disk.geometry().block_size);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = (co_await partition::read_table<32>(disk, buffer)).value();
  if (table.k == partition::kind::none)
    throw std::runtime_error("no table is found");
  if (table.k == partition::kind::gpt && table.primary != partition::copy_state::sound)
    throw std::runtime_error("the second copy of the table may be an old one");
  if (table.dropped != 0)
    throw std::runtime_error("more than 32 partitions");
  std::optional<part_type> found;
  for (const partition::partition_info& part : table.partitions())
    if (is_called(part, name)) {
      if (found)
        co_return std::nullopt;
      found.emplace(disk, part.first, part.count);
    }
  co_return found;
}
// guide: end

// guide: use
vtr::task<void> use(disk_type& disk, std::u16string_view name) {
  auto part = co_await find(disk, name);
  if (!part) {
    std::puts("no such partition, or two");
    co_return;
  }
  std::printf("%llu blocks\n", static_cast<unsigned long long>(part->geometry().block_count));

  std::vector<std::byte> memory(part->geometry().block_size, std::byte{0x2a});
  for (const std::uint64_t block : {std::uint64_t{0}, part->geometry().block_count}) {
    vtr::lease bytes = vtr::lease::borrow(memory);
    bytes.commit(static_cast<std::uint32_t>(memory.size()));
    const auto written = co_await part->write_blocks(block, std::move(bytes));
    std::printf("block %llu: %s\n", static_cast<unsigned long long>(block),
                written.status ? "written" : vtr::errc_name(written.status.error()));
  }
  const auto safe = co_await part->flush(); // of the whole disk
  std::printf("safe from a power cut: %s\n", safe ? "yes" : "no");
}
// guide: end

vtr::task<void> report(vtr::task<void> work) {
  try {
    co_await std::move(work);
  } catch (const std::bad_expected_access<partition::error>& e) {
    std::printf("cannot tell: %s\n", partition::describe(e.error()));
  } catch (const std::runtime_error& e) {
    std::printf("cannot tell: %s\n", e.what());
  }
}

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(report(std::move(work)));
  while (disk.poll()) {
  }
}

int main() {
  using partition::guid;
  constexpr auto type = partition::type_guid::linux_data;
  std::vector<std::byte> image(4 << 20);
  const std::array parts{
      partition::gpt_spec{type, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D11"), 2048, 4095, 0,
                          "program"},
      partition::gpt_spec{type, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D12"), 4096, 4351, 0,
                          "settings"}};
  if (!partition::build_gpt(image, 512, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D10"), parts))
    return 1;
  disk_type disk({.volatile_cache = false}, image, {}, {});
  run(disk, use(disk, u"settings"));
  run(disk, use(disk, u"photos"));
  std::printf("changed: block 4096 %s, block 4352 %s\n",
              image[std::size_t{4096} * 512] == std::byte{0x2a} ? "yes" : "no",
              image[std::size_t{4352} * 512] == std::byte{0x2a} ? "yes" : "no");
  disk.fail_next(1);
  run(disk, use(disk, u"settings"));
  std::ranges::fill(std::span(image).first(512), std::byte{0});
  run(disk, use(disk, u"settings"));
}
