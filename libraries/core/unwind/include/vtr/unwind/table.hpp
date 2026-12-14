// Finding the FDE that covers a program counter: a binary search of .eh_frame_hdr's
// sorted table (the Linux Standard Base Core Specification 5.0, section 10.6.2), or, in
// an image without that table, a scan of every record of .eh_frame.
//
// The search table is taken when its entries have one fixed-size, data-relative encoding
// (udata4, sdata4, udata8 or sdata8 with DW_EH_PE_datarel, which every linker writes);
// another encoding, or no table, falls back to the scan. The table's count is bounded by
// the section (a count the bytes cannot hold is `truncated`). The entry found must name
// an FDE inside .eh_frame whose range holds the program counter; else `no_entry`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>

#include <vtr/unwind/cfi.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind {

// An image's unwind tables. `eh_frame_hdr` may be empty (the scan is used).
template <class Word>
struct tables {
  section<Word> eh_frame_hdr;
  section<Word> eh_frame;
};

// The FDE whose scan of .eh_frame covers `pc`, record by record.
template <class Word, class Memory>
constexpr std::expected<fde<Word>, error> scan_fde(section<Word> eh_frame, Word pc,
                                                   const Memory& memory) noexcept {
  std::size_t offset = 0;
  while (offset < eh_frame.bytes.size()) {
    const auto rec = read_record(eh_frame, offset);
    if (!rec) {
      return std::unexpected(rec.error());
    }
    if (rec->terminator) {
      break;
    }
    if (rec->id != 0) {
      const auto f = parse_fde(eh_frame, offset, memory);
      if (!f) {
        return std::unexpected(f.error());
      }
      if (f->pc_begin <= pc && pc < f->pc_end) {
        return *f;
      }
    }
    offset = rec->end;
  }
  return std::unexpected(error::no_entry);
}

// The FDE covering `pc`, through the search table when there is one.
template <class Word, class Memory>
constexpr std::expected<fde<Word>, error> find_fde(const tables<Word>& image, Word pc,
                                                   const Memory& memory) noexcept {
  const section<Word>& hdr = image.eh_frame_hdr;
  if (hdr.bytes.size() < 4) {
    return scan_fde(image.eh_frame, pc, memory);
  }
  reader<Word> in(hdr, 0, hdr.bytes.size());
  const std::uint8_t version = in.u8();
  const std::uint8_t frame_encoding = in.u8();
  const std::uint8_t count_encoding = in.u8();
  const std::uint8_t table_encoding = in.u8();
  if (version != 1) {
    return std::unexpected(error::unsupported);
  }
  if (frame_encoding != pe::omit) {
    (void)in.pointer(frame_encoding, memory, hdr.address); // .eh_frame's address: given
  }
  const std::size_t entry = encoded_size<Word>(table_encoding);
  if (count_encoding == pe::omit || table_encoding == pe::omit || entry < 4 ||
      (table_encoding & 0x70U) != pe::datarel || (table_encoding & pe::indirect) != 0) {
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    return scan_fde(image.eh_frame, pc, memory);
  }
  const std::uint64_t count = in.pointer(count_encoding, memory, hdr.address);
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  const std::size_t start = in.offset();
  if (count > (hdr.bytes.size() - start) / (2 * entry)) {
    return std::unexpected(error::truncated);
  }
  // The last entry whose initial location is at or below pc.
  std::size_t low = 0;
  auto high = static_cast<std::size_t>(count);
  Word found_fde = 0;
  bool found = false;
  while (low < high) {
    const std::size_t mid = low + (high - low) / 2;
    reader<Word> at(hdr, start + mid * 2 * entry, hdr.bytes.size());
    const Word location = at.pointer(table_encoding, memory, hdr.address);
    const Word address = at.pointer(table_encoding, memory, hdr.address);
    if (at.failed()) {
      return std::unexpected(at.failure());
    }
    if (location <= pc) {
      found = true;
      found_fde = address;
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  if (!found) {
    return std::unexpected(error::no_entry);
  }
  const auto offset = image.eh_frame.offset_of(found_fde);
  if (!offset) {
    return std::unexpected(error::malformed);
  }
  auto f = parse_fde(image.eh_frame, *offset, memory);
  if (!f) {
    return std::unexpected(f.error());
  }
  if (pc < f->pc_begin || pc >= f->pc_end) {
    return std::unexpected(error::no_entry);
  }
  return f;
}

} // namespace vtr::unwind
