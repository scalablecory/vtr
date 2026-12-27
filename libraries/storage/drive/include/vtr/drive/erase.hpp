// What a program tells the person whose medium it may be about to erase (decision 0267): which
// partition erase_partition() would take, and where erase_and_format() has met something that
// nobody has spoken of.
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
  io::cancel_token stop{};                        // ends the look, and then nothing is written
  std::optional<data_place>* out_found = nullptr; // what it met, when it throws may_hold_files
};

// The partition that erase_partition() would take, for the person who is asked.
struct partition_there {
  partition::partition_info part{}; // part.number, part.name, part.type and the others
  std::uint64_t bytes = 0;          // its size
  // What seems to be in it. `something_else`: written, and not known here, as Linux's file systems.
  // `nothing_known`: blank, as far as partition::find_data() looks.
  partition::contents holds = partition::contents::nothing_known;
  // Whose table it is in: the GPT's own number, or the four bytes of an MBR; and the number of the
  // medium, on a device that can tell when it was away. erase_partition() compares them.
  partition::guid disk{};
  std::uint64_t medium = 0;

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
