// The records of .eh_frame: Common Information Entries (CIE) and Frame Description
// Entries (FDE), as the Linux Standard Base Core Specification 5.0 (section 10.6) lays
// them out over DWARF 5's call frame information (section 6.4.1).
//
// Taken: CIE versions 1, 3 and 4; the 32-bit and the extended (64-bit) length; the
// augmentations "z", "L", "P", "R", "S", "B" and "G" ("B": AArch64 return addresses
// signed with the B key; "G": MTE-tagged stack frames; neither changes the parse). Any
// other augmentation, or one that does not start with "z", is `unsupported`: without
// the "z" length the rest of the record cannot be found.
//
// Every field is bounded by its record, and every record by its section: a record whose
// length runs past the section is `truncated`; an augmentation whose data overruns its
// "z" length is `malformed`. An FDE's CIE pointer must name a CIE inside the section.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>

#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind {

// A record's place: where it starts (its length field), where its body starts (after
// the CIE id or pointer), where it ends, and the id or CIE pointer it holds.
struct record {
  std::size_t offset = 0;
  std::size_t body = 0;
  std::size_t end = 0;
  std::uint32_t id = 0;    // 0 for a CIE, else the FDE's distance back to its CIE
  bool terminator = false; // a zero length: the end of the records
};

// Reads the record header at `offset`. Fails `truncated` when the header or the length
// it states runs past the section.
template <class Word>
constexpr std::expected<record, error> read_record(section<Word> sec, std::size_t offset) noexcept {
  reader<Word> in(sec, offset, sec.bytes.size());
  record r{.offset = offset};
  std::uint64_t length = in.fixed(4);
  if (!in.failed() && length == 0) {
    r.terminator = true;
    r.body = r.end = in.offset();
    return r;
  }
  if (length == 0xffffffffU) {
    length = in.fixed(8);
  }
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  const std::size_t start = in.offset();
  if (length > sec.bytes.size() - start || length < 4) {
    return std::unexpected(length < 4 ? error::malformed : error::truncated);
  }
  r.end = start + static_cast<std::size_t>(length);
  r.id = static_cast<std::uint32_t>(in.fixed(4));
  r.body = in.offset();
  return r;
}

// One CIE: what its FDEs share.
template <class Word>
struct cie {
  std::size_t offset = 0;           // of its length field in .eh_frame
  std::uint64_t code_alignment = 1; // advance_loc operands are multiplied by it
  std::int64_t data_alignment = 1;  // offset operands are multiplied by it
  std::uint64_t return_column = 0;  // the DWARF register holding the return address
  std::uint8_t fde_encoding = pe::absptr;
  std::uint8_t lsda_encoding = pe::omit;
  Word personality = 0;         // the personality routine, 0 for none
  bool signal_frame = false;    // "S": the frame its FDEs describe is a trap frame
  bool augmented = false;       // "z": each FDE has an augmentation length
  std::size_t instructions = 0; // the initial instructions run from here
  std::size_t end = 0;          // to here
};

// One FDE, with its CIE.
template <class Word>
struct fde {
  std::size_t offset = 0;
  Word pc_begin = 0;
  Word pc_end = 0; // one past the last covered address
  Word lsda = 0;   // the language-specific data area, 0 for none
  std::size_t instructions = 0;
  std::size_t end = 0;
  cie<Word> common;
};

// Parses the CIE at `offset` (its length field). `memory` serves an indirect personality
// pointer.
template <class Word, class Memory>
constexpr std::expected<cie<Word>, error> parse_cie(section<Word> sec, std::size_t offset,
                                                    const Memory& memory) noexcept {
  const auto rec = read_record(sec, offset);
  if (!rec) {
    return std::unexpected(rec.error());
  }
  if (rec->terminator || rec->id != 0) {
    return std::unexpected(error::malformed);
  }
  reader<Word> in(sec, rec->body, rec->end);
  cie<Word> out{.offset = offset, .end = rec->end};
  const std::uint8_t version = in.u8();
  if (!in.failed() && version != 1 && version != 3 && version != 4) {
    return std::unexpected(error::unsupported);
  }
  std::array<char, 8> aug{};
  const std::size_t aug_length = in.string(aug);
  if (version == 4) {
    const std::uint8_t address_size = in.u8();
    const std::uint8_t segment_size = in.u8();
    if (!in.failed() && (address_size != sizeof(Word) || segment_size != 0)) {
      return std::unexpected(error::unsupported);
    }
  }
  out.code_alignment = in.uleb();
  out.data_alignment = in.sleb();
  out.return_column = version == 1 ? in.u8() : in.uleb();
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  if (aug_length > 0) {
    if (aug[0] != 'z') {
      return std::unexpected(error::unsupported);
    }
    out.augmented = true;
    const std::uint64_t data_length = in.uleb();
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    if (data_length > in.end() - in.offset()) {
      return std::unexpected(error::malformed);
    }
    const std::size_t data_end = in.offset() + static_cast<std::size_t>(data_length);
    reader<Word> data(sec, in.offset(), data_end);
    for (std::size_t i = 1; i < aug_length; ++i) {
      switch (aug[i]) {
      case 'L':
        out.lsda_encoding = data.u8();
        break;
      case 'R':
        out.fde_encoding = data.u8();
        break;
      case 'P': {
        const std::uint8_t encoding = data.u8();
        out.personality = data.pointer(encoding, memory);
        break;
      }
      case 'S':
        out.signal_frame = true;
        break;
      case 'B':
      case 'G':
        break;
      default:
        return std::unexpected(error::unsupported);
      }
    }
    if (data.failed()) {
      return std::unexpected(data.failure() == error::truncated ? error::malformed
                                                                : data.failure());
    }
    in.skip(data_length);
  }
  out.instructions = in.offset();
  return out;
}

// Parses the FDE at `offset`, and its CIE.
template <class Word, class Memory>
constexpr std::expected<fde<Word>, error> parse_fde(section<Word> sec, std::size_t offset,
                                                    const Memory& memory) noexcept {
  const auto rec = read_record(sec, offset);
  if (!rec) {
    return std::unexpected(rec.error());
  }
  if (rec->terminator || rec->id == 0) {
    return std::unexpected(error::malformed);
  }
  // The CIE pointer counts back from its own field, which ends at rec->body.
  const std::size_t pointer_field = rec->body - 4;
  if (rec->id > pointer_field) {
    return std::unexpected(error::malformed);
  }
  auto common = parse_cie(sec, pointer_field - rec->id, memory);
  if (!common) {
    return std::unexpected(common.error() == error::truncated ? error::malformed : common.error());
  }
  reader<Word> in(sec, rec->body, rec->end);
  fde<Word> out{.offset = offset, .end = rec->end, .common = *common};
  out.pc_begin = in.pointer(common->fde_encoding, memory);
  // The range has the format of the start but is a length: no pcrel, no indirection.
  const auto range = in.pointer(static_cast<std::uint8_t>(common->fde_encoding & 0x0fU), memory);
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  out.pc_end = static_cast<Word>(out.pc_begin + range);
  if (out.pc_end < out.pc_begin) {
    return std::unexpected(error::malformed);
  }
  if (common->augmented) {
    const std::uint64_t data_length = in.uleb();
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    if (data_length > in.end() - in.offset()) {
      return std::unexpected(error::malformed);
    }
    const std::size_t data_end = in.offset() + static_cast<std::size_t>(data_length);
    if (common->lsda_encoding != pe::omit && data_length > 0) {
      reader<Word> data(sec, in.offset(), data_end);
      out.lsda = data.pointer(common->lsda_encoding, memory);
      if (data.failed()) {
        return std::unexpected(data.failure() == error::truncated ? error::malformed
                                                                  : data.failure());
      }
    }
    in.skip(data_length);
  }
  out.instructions = in.offset();
  return out;
}

} // namespace vtr::unwind
