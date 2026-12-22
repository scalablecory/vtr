// qpack's test fixtures: a decoder and an encoder over vectors, and hex helpers.
#pragma once

#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace qpack_fixture {

namespace qp = vtr::qpack;

inline std::vector<std::byte> unhex(std::string_view h) {
  std::vector<std::byte> out;
  auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i + 1 < h.size(); ++i) {
    if (h[i] == ' ')
      continue;
    out.push_back(static_cast<std::byte>(nibble(h[i]) * 16 + nibble(h[i + 1])));
    ++i;
  }
  return out;
}

inline std::string hex(std::span<const std::byte> b) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string s;
  for (std::byte x : b) {
    s += digits[static_cast<unsigned>(x) >> 4];
    s += digits[static_cast<unsigned>(x) & 15];
  }
  return s;
}

// A decoder with its table and scratch over vectors of `max_capacity`.
struct decoding {
  std::vector<char> bytes, scratch;
  std::vector<qp::dynamic_table::slot> slots;
  qp::dynamic_table table;
  qp::decoder dec;
  std::vector<char> out_bytes;
  std::vector<qp::field_line> fields;

  explicit decoding(std::size_t max_capacity, std::size_t out_size = 4096,
                    std::size_t field_count = 64)
      : bytes(max_capacity), scratch(max_capacity), slots(max_capacity / 32), table(bytes, slots),
        dec(table, scratch), out_bytes(out_size), fields(field_count) {}

  std::expected<std::size_t, qp::error> instructions(std::span<const std::byte> b) {
    return dec.on_encoder_stream(b);
  }
  std::expected<std::size_t, qp::error> instructions(std::string_view h) {
    return instructions(unhex(h));
  }
  std::expected<qp::decoded, qp::error> section(std::span<const std::byte> b) {
    return dec.decode(b, {out_bytes, fields, ~std::uint64_t{0}});
  }
  std::expected<qp::decoded, qp::error> section(std::string_view h) { return section(unhex(h)); }
  std::string line(std::size_t i) const {
    return std::string(fields[i].name) + ": " + std::string(fields[i].value);
  }
};

// An encoder with its table and section records.
struct encoding {
  std::vector<char> bytes;
  std::vector<qp::dynamic_table::slot> slots;
  std::vector<qp::section_record> records;
  qp::dynamic_table table;
  qp::encoder enc;
  std::vector<std::byte> stream, lines;
  std::size_t stream_used = 0, lines_used = 0;

  encoding(std::size_t max_capacity, std::size_t records_count, std::size_t out_size = 4096)
      : bytes(max_capacity), slots(max_capacity / 32), records(records_count), table(bytes, slots),
        enc(table, records), stream(out_size), lines(out_size) {}

  void add(std::string_view name, std::string_view value,
           qp::indexing mode = qp::indexing::incremental) {
    const qp::written w =
        enc.encode(lines.data() + lines_used, stream.data() + stream_used, name, value, mode);
    lines_used += w.section;
    stream_used += w.stream;
  }
  // The prefix and the lines of the section ended now, as sent.
  std::vector<std::byte> end_bytes() {
    std::byte prefix[qp::encoder::max_prefix_size];
    const std::size_t n = enc.end_section(prefix);
    std::vector<std::byte> s(prefix, prefix + n);
    s.insert(s.end(), lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(lines_used));
    lines_used = 0;
    return s;
  }
  std::string end() { return hex(end_bytes()); }
  std::vector<std::byte> take_stream_bytes() {
    std::vector<std::byte> s(stream.begin(),
                             stream.begin() + static_cast<std::ptrdiff_t>(stream_used));
    stream_used = 0;
    return s;
  }
  std::string take_stream() { return hex(take_stream_bytes()); }
};

} // namespace qpack_fixture
