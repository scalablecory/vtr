// Says how large a disk is and what partitions it has. It reads, and writes nothing.
#pragma once

#include <cstddef>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/partition/partition.hpp>

inline const char* kind_of(const vtr::partition::partition_info& part) {
  namespace type = vtr::partition::type_guid;
  if (part.type == type::efi_system || part.mbr_type == 0xef)
    return "what the firmware starts";
  if (part.type == type::linux_data || part.mbr_type == 0x83)
    return "Linux files";
  if (part.type == type::basic_data || part.mbr_type == 0x07)
    return "Windows files";
  return "something else";
}

// `block` has room for one block of the disk. `print` takes what printf takes. Throws a
// vtr::failure when the disk fails.
template <class Disk, class Print>
vtr::task<void> report(Disk& disk, vtr::lease block, Print print) {
  const vtr::io::block_geometry shape = disk.geometry();
  const auto megabytes = [&shape](std::uint64_t blocks) {
    return static_cast<unsigned long long>(blocks * shape.block_size / 1'000'000);
  };
  print("%llu MB, in blocks of %u bytes\n", megabytes(shape.block_count), shape.block_size);

  const auto table = co_await vtr::partition::read_table(disk, block);
  if (!table) {
    print("  its partition table is damaged\n");
    co_return;
  }
  for (const auto& part : table->partitions())
    print("  %llu MB: %s\n", megabytes(part.count), kind_of(part));
  if (table->dropped != 0) // it keeps the first 16
    print("  and %u more\n", static_cast<unsigned>(table->dropped));
  if (table->count == 0)
    print("  no partitions\n");
}
