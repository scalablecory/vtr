// The language-specific data area of a function: the table GCC and Clang write into
// .gcc_except_table for the C++ personality routine (Itanium C++ ABI, exception handling,
// section 1.5's "language-specific data area"; the layout is the one both compilers
// emit, as LSB 5.0 names its DW_EH_PE encodings):
//
//   header      LPStart encoding (u8) [LPStart], type table encoding (u8)
//               [type table end: ULEB128 offset from just after it],
//               call-site encoding (u8), call-site table length (ULEB128)
//   call sites  start, length, landing pad (each in the call-site encoding, start and
//               length from the function's start, the pad from LPStart; 0 is none),
//               action (ULEB128: 1 + the record's offset in the action table; 0 none)
//   actions     filter (SLEB128: > 0 a type-table index, 0 a cleanup, < 0 an exception
//               specification's offset + 1 past the type table's end), next (SLEB128:
//               the next record's displacement from this field, 0 for none)
//   types       encoded type-info pointers, index 1 just before the table's end; 0 is a
//               catch(...); exception specifications follow the end as ULEB128 indices,
//               each list ending in 0
//
// The table is input the image carries, so every read is bounded by the section it is
// in (.gcc_except_table, which the caller passes whole: the type table lies before an
// LSDA's own bytes), an action chain by `max_actions` records and an exception
// specification by `max_spec_types` types (past either, `limit`). Failures are the
// unwinder's `error` values; nothing here allocates or throws (the personality routine
// runs inside a throw).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include <vtr/unwind/encoding.hpp>

namespace vtr::cxxabi {

inline constexpr std::size_t max_actions = 64;
inline constexpr std::size_t max_spec_types = 64;

// What an LSDA's header says, as offsets into the section holding it.
template <class Word>
struct lsda_header {
  Word landing_base = 0; // LPStart: the function's start unless the header names one
  std::uint8_t type_encoding = unwind::pe::omit;
  std::size_t types_end = 0; // the type table's end (with type_encoding not omit)
  std::uint8_t call_site_encoding = 0;
  std::size_t call_sites = 0;     // the call-site table's first byte
  std::size_t call_sites_end = 0; // its end, and the action table's start
};

// One call-site record, with its addresses resolved.
template <class Word>
struct call_site {
  Word start = 0;       // the first address it covers
  Word end = 0;         // one past the last
  Word landing_pad = 0; // 0: none (an exception passes through)
  std::uint64_t action = 0;
};

// The header of the LSDA at address `lsda` in `table`; `region_start` is its function's
// start (the default LPStart). `memory` serves an indirect LPStart.
template <class Word, class Memory>
constexpr std::expected<lsda_header<Word>, unwind::error>
parse_header(unwind::section<Word> table, Word lsda, Word region_start,
             const Memory& memory) noexcept {
  const auto at = table.offset_of(lsda);
  if (!at) {
    return std::unexpected(unwind::error::truncated);
  }
  unwind::reader<Word> in(table, *at, table.bytes.size());
  lsda_header<Word> h;
  h.landing_base = region_start;
  const std::uint8_t landing_encoding = in.u8();
  if (!in.failed() && landing_encoding != unwind::pe::omit) {
    h.landing_base = in.pointer(landing_encoding, memory);
  }
  h.type_encoding = in.u8();
  if (!in.failed() && h.type_encoding != unwind::pe::omit) {
    const std::uint64_t offset = in.uleb();
    if (!in.failed() && offset > table.bytes.size() - in.offset()) {
      return std::unexpected(unwind::error::truncated);
    }
    h.types_end = in.offset() + static_cast<std::size_t>(offset);
  }
  h.call_site_encoding = in.u8();
  const std::uint64_t length = in.uleb();
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  if (length > table.bytes.size() - in.offset()) {
    return std::unexpected(unwind::error::truncated);
  }
  h.call_sites = in.offset();
  h.call_sites_end = in.offset() + static_cast<std::size_t>(length);
  return h;
}

// The call site covering `ip`, or nullopt when none does (the ABI's "terminate": a call
// the compiler marked as never throwing). The records are sorted by start, so the search
// stops at the first that starts past `ip`.
template <class Word, class Memory>
constexpr std::expected<std::optional<call_site<Word>>, unwind::error>
find_call_site(unwind::section<Word> table, const lsda_header<Word>& header, Word region_start,
               Word ip, const Memory& memory) noexcept {
  unwind::reader<Word> in(table, header.call_sites, header.call_sites_end);
  while (!in.at_end()) {
    const Word start = in.pointer(header.call_site_encoding, memory);
    const Word length = in.pointer(header.call_site_encoding, memory);
    const Word pad = in.pointer(header.call_site_encoding, memory);
    const std::uint64_t action = in.uleb();
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    const auto begin = static_cast<Word>(region_start + start);
    if (ip < begin) {
      break;
    }
    if (ip - begin < length) {
      return call_site<Word>{.start = begin,
                             .end = static_cast<Word>(begin + length),
                             .landing_pad =
                                 pad == 0 ? Word{0} : static_cast<Word>(header.landing_base + pad),
                             .action = action};
    }
  }
  return std::optional<call_site<Word>>{};
}

// The filters of the action chain that starts at `action` (a call site's, 1-based),
// in order, each passed to `visit`; the walk ends at a record with no next, or when
// `visit` returns false. More than `max_actions` records is `limit`.
template <class Word, class Visit>
constexpr std::expected<void, unwind::error>
walk_actions(unwind::section<Word> table, const lsda_header<Word>& header, std::uint64_t action,
             Visit&& visit) noexcept {
  if (action == 0 || action - 1 > table.bytes.size() - header.call_sites_end) {
    return std::unexpected(unwind::error::truncated);
  }
  std::size_t at = header.call_sites_end + static_cast<std::size_t>(action - 1);
  for (std::size_t n = 0; n < max_actions; ++n) {
    unwind::reader<Word> in(table, at, table.bytes.size());
    const std::int64_t filter = in.sleb();
    const std::size_t next_field = in.offset();
    const std::int64_t displacement = in.sleb();
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    if (!visit(filter) || displacement == 0) {
      return {};
    }
    // next_field is a byte offset and displacement a signed offset from it; both ends are
    // checked, so a sum past the table or over the integer's range is truncated.
    const auto from = static_cast<std::uint64_t>(next_field);
    const auto target = from + static_cast<std::uint64_t>(displacement);
    const bool wrapped = displacement >= 0 ? target < from : target > from;
    if (wrapped || target >= table.bytes.size()) {
      return std::unexpected(unwind::error::truncated);
    }
    at = static_cast<std::size_t>(target);
  }
  return std::unexpected(unwind::error::limit);
}

// The type-info address of type-table entry `index` (1-based, counted back from the
// table's end); 0 is a catch(...). A zero entry stays 0 whatever the encoding's
// application (pc-relative, indirect), as compilers write catch (...) in a
// position-independent image.
template <class Word, class Memory>
constexpr std::expected<Word, unwind::error>
type_at(unwind::section<Word> table, const lsda_header<Word>& header, std::uint64_t index,
        const Memory& memory) noexcept {
  if (header.type_encoding == unwind::pe::omit) {
    return std::unexpected(unwind::error::malformed);
  }
  const std::size_t size = unwind::encoded_size<Word>(header.type_encoding);
  if (size == 0) {
    return std::unexpected(unwind::error::unsupported);
  }
  if (index == 0 || index > header.types_end / size) {
    return std::unexpected(unwind::error::truncated);
  }
  const std::size_t at = header.types_end - static_cast<std::size_t>(index) * size;
  unwind::reader<Word> raw(table, at, header.types_end);
  if (raw.pointer(header.type_encoding & 0x0fU, memory) == 0 && !raw.failed()) {
    return Word{0};
  }
  unwind::reader<Word> in(table, at, header.types_end);
  const Word type = in.pointer(header.type_encoding, memory);
  if (in.failed()) {
    return std::unexpected(in.failure());
  }
  return type;
}

// The type-info addresses of the exception specification a negative `filter` names,
// each passed to `visit` (an empty specification visits none); the walk ends early when
// `visit` returns false. More than `max_spec_types` is `limit`.
template <class Word, class Memory, class Visit>
constexpr std::expected<void, unwind::error>
walk_spec(unwind::section<Word> table, const lsda_header<Word>& header, std::int64_t filter,
          const Memory& memory, Visit&& visit) noexcept {
  if (filter >= 0 || header.type_encoding == unwind::pe::omit) {
    return std::unexpected(unwind::error::malformed);
  }
  // -filter - 1 without overflow at the minimum.
  const std::uint64_t offset = ~static_cast<std::uint64_t>(filter);
  if (offset >= table.bytes.size() - header.types_end) {
    return std::unexpected(unwind::error::truncated);
  }
  unwind::reader<Word> in(table, header.types_end + static_cast<std::size_t>(offset),
                          table.bytes.size());
  for (std::size_t n = 0; n <= max_spec_types; ++n) {
    const std::uint64_t index = in.uleb();
    if (in.failed()) {
      return std::unexpected(in.failure());
    }
    if (index == 0) {
      return {};
    }
    if (n == max_spec_types) {
      break;
    }
    const auto type = type_at(table, header, index, memory);
    if (!type) {
      return std::unexpected(type.error());
    }
    if (!visit(*type)) {
      return {};
    }
  }
  return std::unexpected(unwind::error::limit);
}

} // namespace vtr::cxxabi
