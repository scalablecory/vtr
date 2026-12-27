// Lists the partitions of a disk, as fdisk -l does. The disk may be a card, a drive or a file.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace listing {

namespace partition = vtr::partition;

// The name in a GPT, with a ? for what is not ASCII. A partition in an MBR has none.
inline std::string name_of(const partition::partition_info& part) {
  std::string name;
  for (const char16_t c : part.name) {
    if (c == 0)
      break;
    name += c >= u' ' && c < 0x7f ? static_cast<char>(c) : '?';
  }
  return name;
}

inline const char* type_of(const partition::partition_info& part) {
  namespace gpt = partition::type_guid;
  if (part.type == gpt::efi_system || part.mbr_type == 0xef)
    return "EFI";
  if (part.type == gpt::linux_data || part.mbr_type == 0x83)
    return "Linux";
  if (part.type == gpt::basic_data || part.mbr_type == 0x07)
    return "Windows";
  if (part.mbr_type == 0x0b || part.mbr_type == 0x0c)
    return "FAT32";
  return "other";
}

template <vtr::io::block_device Disk>
vtr::task<void> show(Disk& disk) {
  std::vector<std::byte> memory(disk.geometry().block_size); // for one block at a time
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = co_await partition::read_table(disk, buffer);
  if (!table) {
    std::puts(partition::describe(table.error()));
    co_return;
  }
  if (table->k == partition::kind::none) {
    const auto what = co_await partition::identify(disk, buffer);
    std::puts(what ? partition::describe(*what) : partition::describe(what.error()));
    co_return;
  }
  std::puts("type          first      blocks  name");
  for (const partition::partition_info& part : table->partitions()) {
    const std::string name = name_of(part);
    std::printf("%-7s  %10llu  %10llu  %s\n", type_of(part),
                static_cast<unsigned long long>(part.first),
                static_cast<unsigned long long>(part.count), name.empty() ? "-" : name.c_str());
  }
  if (table->dropped != 0)
    std::printf("and %zu more\n", table->dropped);
  const auto tell = [](const char* which, partition::copy_state copy) {
    if (copy != partition::copy_state::sound && copy != partition::copy_state::absent)
      std::printf("the %s copy of the table %s\n", which, partition::describe(copy));
  };
  tell("first", table->primary);
  tell("second", table->backup);
}

} // namespace listing
