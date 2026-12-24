// Lists the partitions of a disk, as fdisk -l does. The disk may be a card, a drive or a file.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/partition/partition.hpp>

namespace listing {

namespace partition = vtr::partition;

inline const char* in_words(partition::error code) {
  switch (code) {
  case partition::error::too_short:
  case partition::error::no_signature:
  case partition::error::bad_revision:
  case partition::error::bad_size:
  case partition::error::loop: // more than 64 partitions inside another
    return "the table is damaged, or of a kind that this program does not know";
  case partition::error::bad_crc:
    return "the table is damaged, and no good second copy was found";
  case partition::error::bad_lba:
  case partition::error::bad_entry:
    return "the table is damaged, or was made for a larger disk";
  case partition::error::io:
    return "the disk cannot be read";
  }
  return "unknown error";
}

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
    std::puts(in_words(table.error()));
    co_return;
  }
  if (table->k == partition::kind::none) {
    std::puts("no table is found: do not take that for an empty disk");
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
  if (table->k == partition::kind::gpt && !(table->primary_ok && table->backup_ok))
    std::printf("the %s copy of the table is not good\n", table->primary_ok ? "second" : "first");
}

} // namespace listing
