// erase_and_format() takes a blank medium, or a disk or card whose one partition for files is FAT,
// exFAT or NTFS, with everything on it: a disk of a Windows computer in a USB adapter too, and a
// Raspberry Pi's card, which then no longer starts the Pi. It refuses everything else (decision
// 0267). A program that wants to ask the person first begins with partition_to_erase().
//
// This file has what a program can tell that person: which partition erase_partition() would take,
// and where erase_and_format() has met something that nobody has spoken of.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

// A place on a medium where something is written, counted from the beginning of what was to be
// erased: the whole disk or one partition.
struct data_place {
  std::uint64_t bytes = 0;

  // "something is written 64 MiB from its beginning". It names no kind: nothing there was checked
  // but that it is not blank.
  [[nodiscard]] constexpr auto describe() const noexcept {
    return charconv::text<64>([this](std::span<char, 64> out) {
      std::size_t size = 0;
      const auto put = [&](std::string_view part) {
        std::ranges::copy(part, out.data() + size);
        size += part.size();
      };
      const std::uint64_t mib = bytes >> 20;
      put("something is written ");
      if (mib == 0) {
        put("at its beginning");
        return size;
      }
      const bool in_gib = mib >= 10 * 1024;
      size += charconv::format_integer(in_gib ? mib >> 10 : mib, out.subspan(size));
      put(in_gib ? " GiB from its beginning" : " MiB from its beginning");
      return size;
    });
  }
};

// For an erase_and_format() that somebody waits for: on a blank medium it may take seconds until
// it is sure of that.
struct look_options {
  io::cancel_token stop{}; // until the first write it ends the call, and nothing is written
  std::optional<data_place>* out_found = nullptr; // what it met, when it throws may_hold_files
};

// The partition that erase_partition() would take, for the person who is asked.
struct partition_there {
  partition::partition_info part{}; // part.number, part.name, part.type and the others
  std::uint64_t bytes = 0;          // its size
  // What is in it: a volume that is really there (`fat`, `exfat`, `ntfs`), an `unfinished_format`,
  // or `something_else`: written, and not known here, as Linux's file systems. `nothing_known`:
  // blank, as far as partition::find_data() looks. `not_read`: nobody can say, since a read failed
  // or the look was stopped.
  partition::contents holds = partition::contents::not_read;
  // Whose table it is in: the GPT's own number, or the four bytes of an MBR; the number of the
  // medium, on a device that can tell when it was away; and the CRC-32 of the partition's first
  // block, in which a volume has its number. erase_partition() compares them.
  partition::guid disk{};
  std::uint64_t medium = 0;
  std::uint32_t first_block = 0;

  // Whether the same is in it, as far as one can see at once.
  [[nodiscard]] constexpr bool holds_the_same(const partition_there& other) const noexcept {
    return holds == other.holds && first_block == other.first_block;
  }
  // Whether it is the same partition of the same medium, whatever is in it now.
  [[nodiscard]] constexpr bool is_same_as(const partition_there& other) const noexcept {
    return part.first == other.part.first && part.count == other.part.count &&
           part.number == other.part.number && part.mbr_type == other.part.mbr_type &&
           part.type == other.part.type && part.unique == other.part.unique &&
           part.name == other.part.name && bytes == other.bytes && disk == other.disk &&
           medium == other.medium;
  }
};

} // namespace vtr::drive
