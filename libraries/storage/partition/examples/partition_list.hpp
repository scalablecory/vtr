// Lists the partitions of a disk, as fdisk -l does. The disk may be a card, a drive or a file.
#pragma once

#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/partition/disk.hpp>

namespace listing {

namespace partition = vtr::partition;

vtr::task<void> show(vtr::io::block_device auto& disk) {
  const auto table = co_await partition::read_table(disk);
  if (table.k == partition::kind::none) {
    const auto what = co_await partition::identify(disk);
    std::puts(partition::describe(what));
    co_return;
  }
  std::puts("type                         first      blocks  name");
  for (const partition::partition_info& part : table.partitions()) {
    const auto name = part.name_text(); // empty in the old kind of table, which has no names
    std::printf("%-22s  %10llu  %10llu  %s\n", part.type_name(),
                static_cast<unsigned long long>(part.first),
                static_cast<unsigned long long>(part.count), name.empty() ? "-" : name.c_str());
  }
  if (table.dropped != 0)
    std::printf("and %zu more\n", table.dropped);
  const auto tell = [](const char* which, partition::copy_state copy) {
    if (copy != partition::copy_state::sound && copy != partition::copy_state::absent)
      std::printf("the %s copy of the table %s\n", which, partition::describe(copy));
  };
  tell("first", table.primary);
  tell("second", table.backup);
}

} // namespace listing
