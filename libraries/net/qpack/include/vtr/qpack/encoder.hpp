// The QPACK encoder (RFC 9204 2.1, 4.3 to 4.5): field sections written against the static
// table and a mirror of the peer decoder's dynamic table, the encoder instructions that
// keep that table in step, and the peer's decoder instructions applied. Sans-I/O over
// caller storage; nothing allocates.
//
// A section is written field by field between begin_section and end_section: each field
// line goes to the caller's section buffer, and any insertion it makes to the caller's
// encoder-stream buffer, which the caller sends on its encoder stream before (or with)
// the section. end_section writes the prefix (Required Insert Count and Base), which the
// caller puts in front of the lines. The Base is the insert count at begin_section, so
// entries inserted for this section are referenced with post-base indices.
//
// Table policy (decision 0125 item 3): a field marked `indexing::incremental` is inserted
// when its entry takes at most a quarter of the capacity (set_max_insert changes the
// share) and the eviction it needs touches no entry whose insertion is unacknowledged
// (past the Known Received Count) or that an unacknowledged section references (2.1.1);
// an entry not yet acknowledged
// is referenced only while the section's stream may block (2.1.2: SETTINGS_QPACK_BLOCKED_
// STREAMS); otherwise the field is a literal, with a static name reference where one
// exists. An insertion names its entry by a static reference or a literal, never by a
// dynamic one or Duplicate, so an insertion never pins a dynamic entry. A section that
// references the dynamic table is recorded until acknowledged in a caller span; when it is
// full, the section uses the static table and literals only (never blocking).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/qpack/error.hpp>
#include <vtr/qpack/table.hpp>

namespace vtr::qpack {

// How a field may be kept in the dynamic table (the HPACK meanings).
enum class indexing : std::uint8_t {
  incremental, // inserted when the policy allows
  without,     // not inserted (a reference to an entry already there is still used)
  never,       // a literal with the N bit (4.5.4): an intermediary must keep it literal
};

// One unacknowledged section that references the dynamic table.
struct section_record {
  std::uint64_t stream = 0;
  std::uint64_t required_insert_count = 0;
  std::uint64_t smallest = 0; // the smallest absolute index it references (pinned)
};

// What the encoder has done; written only by its own calls.
struct encoder_stats {
  std::uint64_t inserts = 0;     // entries added on the encoder stream
  std::uint64_t sections = 0;    // sections written
  std::uint64_t static_only = 0; // sections written without the dynamic table (records full)
  std::uint64_t blocking = 0;    // sections that reference unacknowledged entries
};

// Octets one encode() call writes.
struct written {
  std::size_t section = 0; // field line octets, into out_section
  std::size_t stream = 0;  // encoder instruction octets, into out_stream
};

// The encoder (see the top of this file).
class encoder {
public:
  // The most octets of a section prefix (two 62-bit integers).
  static constexpr std::size_t max_prefix_size = 20;
  // The most octets encode() writes for this field into each buffer.
  static constexpr std::size_t max_line_size(std::string_view name,
                                             std::string_view value) noexcept {
    return 3 * 10 + name.size() + value.size();
  }

  // Without a table: the static table and literals only.
  encoder() noexcept = default;
  // `table` mirrors the peer's table (its storage bounds the capacity used); `sections`
  // holds the unacknowledged sections. Both must outlive the encoder.
  encoder(dynamic_table& table, std::span<section_record> sections) noexcept;

  // The peer's SETTINGS_QPACK_MAX_TABLE_CAPACITY and SETTINGS_QPACK_BLOCKED_STREAMS: the
  // capacity becomes the smaller of that maximum and the table's storage, announced with
  // a Set Dynamic Table Capacity written into `out_stream` (at most max_instruction_size
  // octets; 0 written when it stays 0). Call once, before the first section.
  std::size_t configure(std::byte* out_stream, std::uint64_t peer_max_capacity,
                        std::uint64_t peer_blocked_streams) noexcept;

  // Starts a section for `stream`.
  void begin_section(std::uint64_t stream) noexcept;
  // Writes one field line (its name lowercased) into `out_section` and any insertion into
  // `out_stream`; each must hold max_line_size(name, value) octets.
  written encode(std::byte* out_section, std::byte* out_stream, std::string_view name,
                 std::string_view value, indexing mode = indexing::incremental) noexcept;
  // Ends the section: writes its prefix (at most max_prefix_size octets) into `out` and
  // records it when it references the dynamic table.
  std::size_t end_section(std::byte* out) noexcept;

  // Applies the whole decoder instructions at the start of `in` (4.4) and returns the
  // octets they took; a partial one at the end is left. decoder_stream_error for an
  // acknowledgment of a stream with no unacknowledged section, an increment of zero or
  // past the inserts sent, or a malformed integer.
  std::expected<std::size_t, error> on_decoder_stream(std::span<const std::byte> in) noexcept;

  // Huffman-codes strings where shorter (the default); off, every string is raw.
  void set_huffman(bool on) noexcept { huffman_ = on; }
  // The largest entry (name, value and 32) the encoder inserts; configure sets it to a
  // quarter of the capacity.
  void set_max_insert(std::uint64_t octets) noexcept { max_insert_ = octets; }

  [[nodiscard]] std::uint64_t known_received_count() const noexcept { return known_; }
  [[nodiscard]] std::size_t unacknowledged() const noexcept { return count_; }
  [[nodiscard]] const dynamic_table* table() const noexcept { return table_; }
  [[nodiscard]] const encoder_stats& stats() const noexcept { return stats_; }

private:
  static constexpr std::size_t max_instruction_size = 10;
  [[nodiscard]] std::uint64_t pinned() const noexcept;
  [[nodiscard]] bool stream_blocked(std::uint64_t stream) const noexcept;
  [[nodiscard]] std::size_t blocked_streams() const noexcept;
  std::size_t insert(std::byte* out_stream, std::string_view name, std::string_view value,
                     std::uint64_t static_name) noexcept;
  void reference(std::uint64_t absolute) noexcept;
  void remove(std::size_t index) noexcept;

  dynamic_table* table_ = nullptr;
  std::span<section_record> sections_;
  std::size_t count_ = 0;          // records in use, oldest first
  std::uint64_t known_ = 0;        // Known Received Count (2.1.4)
  std::uint64_t max_entries_ = 0;  // the peer's maximum capacity / 32 (4.5.1.1)
  std::uint64_t peer_blocked_ = 0; // SETTINGS_QPACK_BLOCKED_STREAMS
  std::uint64_t max_insert_ = 0;   // the largest entry inserted (set_max_insert)
  // The section being written: its stream, Base, Required Insert Count, smallest
  // reference, and what it may use (`dynamic`: any entry; `may_block`: unacknowledged
  // ones too).
  std::uint64_t stream_ = 0, base_ = 0, ric_ = 0, smallest_ = 0;
  bool dynamic_ = false, may_block_ = false;
  bool huffman_ = true;
  encoder_stats stats_;
};

} // namespace vtr::qpack
