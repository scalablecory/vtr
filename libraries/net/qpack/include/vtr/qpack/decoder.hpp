// The QPACK decoder (RFC 9204 2.2, 4.3 to 4.5): the peer's encoder instructions applied to
// a dynamic table, field sections decoded against it, and the decoder instructions the
// caller sends back. Sans-I/O over caller storage; nothing allocates.
//
// What the caller does (decision 0125 item 2): feeds the bytes of the peer's encoder
// stream to on_encoder_stream (whole instructions are applied; the caller keeps a partial
// one and feeds it again with what follows); decodes each field section with decode(),
// which reports `blocked` without consuming it while its Required Insert Count is ahead
// of the table (the caller holds the section and decodes it again after more encoder
// stream bytes, and counts blocked streams against its SETTINGS_QPACK_BLOCKED_STREAMS);
// and writes, on its decoder stream, a Section Acknowledgment after each decoded section
// whose Required Insert Count is not zero, a Stream Cancellation for a stream whose reset
// it read or whose reading it abandoned, a section seen or not (2.2.2.2), and an Insert
// Count Increment when
// insert_count_increment has one. Nothing is queued here: what is owed is the caller's.
//
// Bounded work: an instruction or a section is processed in time linear in its size. A
// literal on the encoder stream that cannot fit the table's capacity (raw octets over it,
// or Huffman octets over four times it: a symbol's code is at most 30 bits) is refused as
// soon as its length is read, so a partial instruction the caller keeps is at most
// max_partial(capacity) octets.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/qpack/error.hpp>
#include <vtr/qpack/table.hpp>

namespace vtr::qpack {

// Where decode() puts a section's field lines: `fields` gets one entry per line, while
// it has room; names and values of literals go into `bytes` (Huffman decoded, or copied);
// a referenced entry's name and value stay where the table holds them (the static table,
// or the dynamic table until the next on_encoder_stream).
struct decode_output {
  std::span<char> bytes;
  std::span<field_line> fields;
  std::uint64_t max_list_size; // sum of name + value + 32 over the lines kept
  // Optional, for an intermediary: never_indexed[i] is set to whether fields[i]'s line was
  // a literal with the N bit (4.5.4 to 4.5.6), one a forwarder MUST send as a literal again
  // with the bit set; an indexed line's is false. Written for each kept line below its
  // size; empty (the default) reports none.
  std::span<bool> never_indexed = {};
};

// One decode()'s result.
struct decoded {
  // The Required Insert Count is ahead of the table: nothing was decoded, and no field
  // filled. Decode the same section again once insert_count() reaches it.
  bool blocked = false;
  std::uint64_t required_insert_count = 0; // 0: no acknowledgment is owed
  std::size_t count = 0;                   // lines kept in out.fields
  std::uint64_t list_size = 0;             // of every line in the section, kept or not
  bool overflow = false;                   // lines were dropped: list, bytes or fields
  std::size_t bytes = 0;                   // octets of out.bytes in use, from the start
};

// What the decoder has done; written only by its own calls.
struct decoder_stats {
  std::uint64_t inserts = 0;   // entries added by the peer's encoder stream
  std::uint64_t sections = 0;  // sections decoded
  std::uint64_t blocked = 0;   // decode() calls answered `blocked`
  std::uint64_t overflows = 0; // sections whose lines did not all fit the output
};

// The decoder (see the top of this file).
class decoder {
public:
  // The most octets one decoder instruction takes (a 62-bit integer after its prefix).
  static constexpr std::size_t max_instruction_size = 10;
  // The most octets of a partial encoder instruction on_encoder_stream leaves unconsumed
  // without refusing it, at this capacity: two integer heads and two strings.
  static constexpr std::uint64_t max_partial(std::uint64_t capacity) noexcept {
    return 2 * max_instruction_size + 8 * capacity;
  }

  // Without a table: the maximum capacity is 0 (every insertion is refused).
  decoder() noexcept = default;
  // `table`'s max_capacity() is what the caller advertises as
  // SETTINGS_QPACK_MAX_TABLE_CAPACITY; `scratch`, at least that many octets, is where an
  // instruction's strings are decoded before they are inserted. Both must outlive the
  // decoder.
  decoder(dynamic_table& table, std::span<char> scratch) noexcept;

  // Applies the whole instructions at the start of `in` (RFC 9204 4.3) and returns the
  // octets they took; a partial instruction at the end is left. encoder_stream_error for a
  // capacity over the maximum, an entry larger than the capacity (as soon as a length
  // says so), a reference to a missing entry, or a bad Huffman string or integer.
  std::expected<std::size_t, error> on_encoder_stream(std::span<const std::byte> in) noexcept;

  // Decodes one encoded field section (RFC 9204 4.5). decompression_failed for a malformed
  // prefix or line, an index past a table, a reference to an evicted entry or one at or
  // above the Required Insert Count, or a Required Insert Count larger than the section
  // needs (allowed by 2.2.1; refused here). Blocked is a value (see `decoded`).
  std::expected<decoded, error> decode(std::span<const std::byte> section,
                                       const decode_output& out) noexcept;
  // The Required Insert Count of an encoded field section, read from its prefix (4.5.1.1)
  // alone: decode() is blocked on the section while insert_count() is below it, so a caller
  // can wait for the inserts before it gives decode() an output. decompression_failed for a
  // malformed prefix, as decode's.
  [[nodiscard]] std::expected<std::uint64_t, error>
  required_insert_count(std::span<const std::byte> section) const noexcept;

  // Writes a Section Acknowledgment for `stream` (4.4.1) into `out`
  // (max_instruction_size octets) and counts the section's inserts as known to the
  // encoder. Returns the octets written.
  std::size_t section_acknowledgment(std::byte* out, std::uint64_t stream,
                                     std::uint64_t required_insert_count) noexcept;
  // Writes a Stream Cancellation for `stream` (4.4.2).
  static std::size_t stream_cancellation(std::byte* out, std::uint64_t stream) noexcept;
  // Writes an Insert Count Increment for the inserts the encoder does not know of yet
  // (4.4.3), and counts them known; 0 (nothing written) when there are none.
  std::size_t insert_count_increment(std::byte* out) noexcept;

  [[nodiscard]] std::uint64_t insert_count() const noexcept {
    return table_ ? table_->insert_count() : 0;
  }
  // Inserts the encoder has been told of (acknowledgments and increments sent).
  [[nodiscard]] std::uint64_t known_received_count() const noexcept { return known_; }
  [[nodiscard]] std::uint64_t max_capacity() const noexcept {
    return table_ ? table_->max_capacity() : 0;
  }
  [[nodiscard]] const dynamic_table* table() const noexcept { return table_; }
  [[nodiscard]] const decoder_stats& stats() const noexcept { return stats_; }

private:
  // One instruction at in[0]: its size, 0 when partial, or the error.
  std::expected<std::size_t, error> instruction(std::span<const std::byte> in) noexcept;
  dynamic_table* table_ = nullptr;
  std::span<char> scratch_;
  std::uint64_t known_ = 0; // known received count (2.1.4), as we have told the encoder
  decoder_stats stats_;
};

} // namespace vtr::qpack
