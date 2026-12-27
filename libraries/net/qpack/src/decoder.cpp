// The QPACK decoder (RFC 9204 2.2, 3.2, 4.3 to 4.5).
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>
#include <vtr/qpack/decoder.hpp>

namespace vtr::qpack {

namespace fc = field_coding;

namespace {

using u64 = std::uint64_t;

constexpr std::uint8_t octet(std::byte b) noexcept { return static_cast<std::uint8_t>(b); }

std::expected<fc::integer<u64>, fc::error> integer_at(std::span<const std::byte> in, std::size_t at,
                                                      int prefix) noexcept {
  return fc::decode_integer<u64>(in.subspan(at), prefix);
}

// An encoder instruction's integer: its value, 0 octets used when partial, or refused.
std::expected<fc::integer<u64>, error> instruction_integer(std::span<const std::byte> in,
                                                           int prefix) noexcept {
  const auto v = integer_at(in, 0, prefix);
  if (v)
    return *v;
  if (v.error() == fc::error::truncated)
    return fc::integer<u64>{0, 0};
  return std::unexpected(error::encoder_stream_error);
}

// One string of an encoder instruction: whole, or partial (more octets are due).
struct instruction_string {
  bool partial = false;
  fc::string_ref ref{};
};

// Reads the string at `at`, moving `at` past it. A length that cannot fit `capacity`
// (raw over it; Huffman over four times it) is refused before its octets arrive.
template <int Prefix>
std::expected<instruction_string, error> string_at(std::span<const std::byte> in, std::size_t& at,
                                                   u64 capacity) noexcept {
  const auto len = integer_at(in, at, Prefix);
  if (!len) {
    if (len.error() == fc::error::truncated)
      return instruction_string{.partial = true};
    return std::unexpected(error::encoder_stream_error);
  }
  const bool huffman = (octet(in[at]) & (1u << Prefix)) != 0;
  if (len->value > (huffman ? 4 * capacity : capacity))
    return std::unexpected(error::encoder_stream_error);
  if (len->used + len->value > in.size() - at)
    return instruction_string{.partial = true};
  const auto r = fc::read_string<Prefix>(in, at);
  if (!r)
    return std::unexpected(error::encoder_stream_error);
  return instruction_string{.ref = *r};
}

} // namespace

decoder::decoder(dynamic_table& table, std::span<char> scratch) noexcept
    : table_(&table), scratch_(scratch) {
  VTR_ASSERT(scratch.size() >= table.max_capacity());
}

std::expected<std::size_t, error>
decoder::on_encoder_stream(std::span<const std::byte> in) noexcept {
  std::size_t done = 0;
  while (done < in.size()) {
    const auto n = instruction(in.subspan(done));
    if (!n)
      return std::unexpected(n.error());
    if (*n == 0)
      break;
    done += *n;
  }
  return done;
}

std::expected<std::size_t, error> decoder::instruction(std::span<const std::byte> in) noexcept {
  const std::uint8_t first = octet(in[0]);
  if ((first & 0xe0) == 0x20) { // Set Dynamic Table Capacity (4.3.1)
    const auto v = instruction_integer(in, 5);
    if (!v || v->used == 0)
      return v ? std::expected<std::size_t, error>(0) : std::unexpected(v.error());
    if (v->value > max_capacity() || (table_ && !table_->set_capacity(v->value)))
      return std::unexpected(error::encoder_stream_error);
    return v->used;
  }
  if (!table_)
    return std::unexpected(error::encoder_stream_error); // no entry fits a capacity of 0
  // At most the table's bytes, a span's size: it fits std::size_t on every target.
  const auto capacity = static_cast<std::size_t>(table_->capacity());
  const u64 held = table_->insert_count() - table_->first();
  if ((first & 0xe0) == 0) { // Duplicate (4.3.4): 000, a 5-bit relative index
    const auto v = instruction_integer(in, 5);
    if (!v || v->used == 0)
      return v ? std::expected<std::size_t, error>(0) : std::unexpected(v.error());
    if (v->value >= held)
      return std::unexpected(error::encoder_stream_error);
    const field_line f = table_->get(table_->insert_count() - 1 - v->value);
    // Copied first: the insertion may evict the entry it duplicates.
    std::memcpy(scratch_.data(), f.name.data(), f.name.size());
    if (!f.value.empty())
      std::memcpy(scratch_.data() + f.name.size(), f.value.data(), f.value.size());
    if (!table_->insert({scratch_.data(), f.name.size()},
                        {scratch_.data() + f.name.size(), f.value.size()}))
      return std::unexpected(error::encoder_stream_error);
    ++stats_.inserts;
    return v->used;
  }
  std::string_view name;
  std::size_t at = 0;
  std::size_t used = 0; // octets of scratch_ holding the name
  if (first & 0x80) {   // Insert with Name Reference (4.3.2): 1T, a 6-bit index
    const auto v = instruction_integer(in, 6);
    if (!v || v->used == 0)
      return v ? std::expected<std::size_t, error>(0) : std::unexpected(v.error());
    at = v->used;
    if (first & 0x40) {
      if (v->value >= static_count)
        return std::unexpected(error::encoder_stream_error);
      name = static_table[v->value].name;
    } else {
      if (v->value >= held)
        return std::unexpected(error::encoder_stream_error);
      const field_line f = table_->get(table_->insert_count() - 1 - v->value);
      std::memcpy(scratch_.data(), f.name.data(), f.name.size()); // it may be evicted
      used = f.name.size();
      name = {scratch_.data(), used};
    }
  } else { // Insert with Literal Name (4.3.3): 01H, a 5-bit length
    const auto s = string_at<5>(in, at, capacity);
    if (!s)
      return std::unexpected(s.error());
    if (s->partial)
      return 0;
    const auto len = fc::decode_string(s->ref, scratch_.first(capacity));
    if (!len || *len > capacity)
      return std::unexpected(error::encoder_stream_error);
    used = *len;
    name = {scratch_.data(), used};
  }
  const auto s = string_at<7>(in, at, capacity);
  if (!s)
    return std::unexpected(s.error());
  if (s->partial)
    return 0;
  const std::size_t room = capacity > used ? capacity - used : 0;
  const auto len = fc::decode_string(s->ref, scratch_.subspan(used, room));
  if (!len || *len > room)
    return std::unexpected(error::encoder_stream_error);
  if (!table_->insert(name, {scratch_.data() + used, *len}))
    return std::unexpected(error::encoder_stream_error); // larger than the capacity (3.2.2)
  ++stats_.inserts;
  return at;
}

namespace {

// A section's prefix (4.5.1): the Required Insert Count and the Base.
struct section_prefix {
  u64 required_insert_count = 0, base = 0;
  std::size_t used = 0;
};

std::expected<section_prefix, error> read_prefix(std::span<const std::byte> in, u64 max_capacity,
                                                 u64 total_inserts) noexcept {
  const auto enc = integer_at(in, 0, 8);
  if (!enc)
    return std::unexpected(error::decompression_failed);
  section_prefix prefix;
  if (enc->value != 0) { // 4.5.1.1
    const u64 max_entries = max_capacity / entry_overhead;
    const u64 full_range = 2 * max_entries;
    if (enc->value > full_range)
      return std::unexpected(error::decompression_failed);
    const u64 max_value = total_inserts + max_entries;
    const u64 max_wrapped = max_value / full_range * full_range;
    u64 ric = max_wrapped + enc->value - 1;
    if (ric > max_value) {
      if (ric <= full_range)
        return std::unexpected(error::decompression_failed);
      ric -= full_range;
    }
    if (ric == 0)
      return std::unexpected(error::decompression_failed);
    prefix.required_insert_count = ric;
  }
  if (enc->used >= in.size())
    return std::unexpected(error::decompression_failed);
  const bool negative = (octet(in[enc->used]) & 0x80) != 0;
  const auto delta = integer_at(in, enc->used, 7);
  if (!delta)
    return std::unexpected(error::decompression_failed);
  if (negative) {
    if (prefix.required_insert_count <= delta->value) // 4.5.1.2: Base must not be negative
      return std::unexpected(error::decompression_failed);
    prefix.base = prefix.required_insert_count - delta->value - 1;
  } else {
    prefix.base = prefix.required_insert_count + delta->value;
  }
  prefix.used = enc->used + delta->used;
  return prefix;
}

// The state one decode() threads through its field lines.
struct section_state {
  const dynamic_table* table;
  const decode_output& out;
  decoded& result;
  u64 base, ric;
  u64 largest = 0;     // one more than the largest absolute index referenced, 0 for none
  std::size_t pos = 0; // octets of out.bytes kept
};

// The dynamic entry at `absolute`, which must be below the Required Insert Count and not
// evicted (2.2.3).
std::expected<field_line, error> dynamic_entry(section_state& st, u64 absolute) noexcept {
  if (absolute >= st.ric || !st.table || absolute < st.table->first())
    return std::unexpected(error::decompression_failed);
  if (absolute + 1 > st.largest)
    st.largest = absolute + 1;
  return st.table->get(absolute);
}

// The entry a relative index names (relative to the Base: 3.2.5).
std::expected<field_line, error> relative_entry(section_state& st, u64 relative) noexcept {
  if (relative >= st.base)
    return std::unexpected(error::decompression_failed);
  return dynamic_entry(st, st.base - 1 - relative);
}

std::expected<field_line, error> static_entry(u64 index) noexcept {
  if (index >= static_count)
    return std::unexpected(error::decompression_failed);
  return static_table[index];
}

// Counts a line of `size` (name, value and 32) and keeps it while the output has room,
// with its N bit (`never`) where out.never_indexed has room; true when kept.
bool emit(section_state& st, std::string_view name, std::string_view value, u64 size,
          bool never) noexcept {
  decoded& d = st.result;
  d.list_size += size;
  if (d.overflow || d.list_size > st.out.max_list_size || d.count == st.out.fields.size()) {
    d.overflow = true;
    return false;
  }
  if (d.count < st.out.never_indexed.size())
    st.out.never_indexed[d.count] = never;
  st.out.fields[d.count++] = {name, value};
  return true;
}

// A literal decoded into out.bytes: its whole length, and its text when it fit.
struct literal {
  std::size_t length = 0;
  bool fits = false;
  std::string_view text;
};

// Reads and decodes the literal at in[at] into out.bytes from `from` (validated whole
// even when it does not fit), moving `at` past it.
template <int Prefix>
std::expected<literal, error> read_literal(section_state& st, std::span<const std::byte> in,
                                           std::size_t& at, std::size_t from) noexcept {
  const auto r = fc::read_string<Prefix>(in, at);
  if (!r)
    return std::unexpected(error::decompression_failed);
  const std::span<char> room =
      from <= st.out.bytes.size() ? st.out.bytes.subspan(from) : std::span<char>{};
  const auto len = fc::decode_string(*r, room);
  if (!len)
    return std::unexpected(error::decompression_failed);
  if (*len > room.size())
    return literal{.length = *len, .fits = false, .text = {}};
  return literal{.length = *len, .fits = true, .text = {room.data(), *len}};
}

// A line with a referenced name and a literal value (4.5.4, 4.5.6), `never` its N bit.
std::expected<void, error> name_and_value(section_state& st, std::span<const std::byte> in,
                                          std::size_t& at, std::string_view name,
                                          bool never) noexcept {
  const auto value = read_literal<7>(st, in, at, st.pos);
  if (!value)
    return std::unexpected(value.error());
  const u64 size = name.size() + value->length + entry_overhead;
  if (!value->fits) {
    st.result.overflow = true;
    st.result.list_size += size;
    return {};
  }
  if (emit(st, name, value->text, size, never))
    st.pos += value->length;
  return {};
}

// A line with a literal name and a literal value (4.5.6).
std::expected<void, error> literal_line(section_state& st, std::span<const std::byte> in,
                                        std::size_t& at) noexcept {
  const std::size_t start = at; // the line's first octet: 001NH
  const auto name = read_literal<3>(st, in, at, st.pos);
  if (!name)
    return std::unexpected(name.error());
  const std::size_t value_from = name->fits ? st.pos + name->length : st.out.bytes.size();
  const auto value = read_literal<7>(st, in, at, value_from);
  if (!value)
    return std::unexpected(value.error());
  const u64 size = name->length + value->length + entry_overhead;
  if (!name->fits || !value->fits) {
    st.result.overflow = true;
    st.result.list_size += size;
    return {};
  }
  if (emit(st, name->text, value->text, size, (octet(in[start]) & 0x10) != 0)) // 001N
    st.pos += name->length + value->length;
  return {};
}

// An entry's line (an indexed field line), counted and kept.
std::expected<void, error> entry_line(section_state& st,
                                      const std::expected<field_line, error>& f) noexcept {
  if (!f)
    return std::unexpected(f.error());
  emit(st, f->name, f->value, f->name.size() + f->value.size() + entry_overhead, false);
  return {};
}

// One field line at in[at] (4.5.2 to 4.5.6); moves `at` past it.
std::expected<void, error> field_line_at(section_state& st, std::span<const std::byte> in,
                                         std::size_t& at) noexcept {
  const std::uint8_t first = octet(in[at]);
  if ((first & 0xe0) == 0x20) // Literal Field Line with Literal Name: 001NH, 3 bits
    return literal_line(st, in, at);
  // The other four start with an index: 1T (6 bits), 01NT (4), 0001 (4) or 0000N (3).
  const int prefix = (first & 0x80) ? 6 : (first & 0xc0) == 0x40 || (first & 0xf0) == 0x10 ? 4 : 3;
  const auto v = integer_at(in, at, prefix);
  if (!v)
    return std::unexpected(error::decompression_failed);
  at += v->used;
  if (first & 0x80) // Indexed Field Line
    return entry_line(st, (first & 0x40) ? static_entry(v->value) : relative_entry(st, v->value));
  if ((first & 0xf0) == 0x10) // Indexed Field Line with Post-Base Index
    return entry_line(st, dynamic_entry(st, st.base + v->value));
  // Literal Field Line with Name Reference (01NT) or Post-Base Name Reference (0000N)
  const auto f = (first & 0xc0) == 0x40
                     ? ((first & 0x10) ? static_entry(v->value) : relative_entry(st, v->value))
                     : dynamic_entry(st, st.base + v->value);
  if (!f)
    return std::unexpected(f.error());
  const bool never = (first & 0xc0) == 0x40 ? (first & 0x20) != 0 : (first & 0x08) != 0;
  return name_and_value(st, in, at, f->name, never); // N: 01N or 0000N
}

} // namespace

std::expected<std::uint64_t, error>
decoder::required_insert_count(std::span<const std::byte> section) const noexcept {
  const auto prefix = read_prefix(section, max_capacity(), insert_count());
  if (!prefix)
    return std::unexpected(prefix.error());
  return prefix->required_insert_count;
}

std::expected<decoded, error> decoder::decode(std::span<const std::byte> section,
                                              const decode_output& out) noexcept {
  const auto prefix = read_prefix(section, max_capacity(), insert_count());
  if (!prefix)
    return std::unexpected(prefix.error());
  decoded d;
  d.required_insert_count = prefix->required_insert_count;
  if (d.required_insert_count > insert_count()) {
    d.blocked = true;
    ++stats_.blocked;
    return d;
  }
  // A Base past 2^62 names no entry, and base + a post-base index must not wrap.
  if (prefix->base > (u64{1} << 62))
    return std::unexpected(error::decompression_failed);
  section_state st{table_, out, d, prefix->base, prefix->required_insert_count};
  std::size_t at = prefix->used;
  while (at < section.size()) {
    const auto r = field_line_at(st, section, at);
    if (!r)
      return std::unexpected(r.error());
  }
  // 2.2.1: the Required Insert Count is one more than the largest entry referenced; a
  // larger one is refused (the RFC allows either).
  if (st.largest != d.required_insert_count)
    return std::unexpected(error::decompression_failed);
  d.bytes = st.pos;
  ++stats_.sections;
  if (d.overflow)
    ++stats_.overflows;
  return d;
}

std::size_t decoder::section_acknowledgment(std::byte* out, std::uint64_t stream,
                                            std::uint64_t required_insert_count) noexcept {
  if (required_insert_count > known_)
    known_ = required_insert_count;
  return fc::encode_integer(out, stream, 7, 0x80);
}

std::size_t decoder::stream_cancellation(std::byte* out, std::uint64_t stream) noexcept {
  return fc::encode_integer(out, stream, 6, 0x40);
}

std::size_t decoder::insert_count_increment(std::byte* out) noexcept {
  const u64 increment = insert_count() - known_;
  if (increment == 0)
    return 0;
  known_ = insert_count();
  return fc::encode_integer(out, increment, 6, 0);
}

} // namespace vtr::qpack
