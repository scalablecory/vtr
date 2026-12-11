// HPACK (RFC 7541): integers, string literals, the Huffman code, the static and dynamic
// tables, and a decoder and an encoder over caller storage. No allocation.
//
// The Huffman code and the static table were generated from RFC 7541 Appendices A and B
// (decision 0048), not typed. Everything an encoder needs at compile time (integers,
// Huffman encoding, static-table lookup) is constexpr, for prepared field blocks
// (prepared.hpp); decoding is in src/hpack.cpp.
//
// Bounded work: decoding a block is linear in its encoded size. A decoded list larger
// than the caller's limit is still decoded (the dynamic table must stay in step with the
// peer's), but its fields are dropped once they no longer fit, so a block that refers to
// a large table entry many times (an "HPACK bomb") costs one comparison per reference.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http2::hpack {

enum class error : std::uint8_t {
  truncated,        // the block ends inside a representation
  integer_overflow, // an integer that does not fit 32 bits (or uses more than 5 octets)
  bad_index,        // index 0, or past the static and dynamic tables
  huffman,          // EOS inside a string, padding over 7 bits or not EOS's leading ones
  size_update,      // a table size update after a field, above the limit, or one missing
};

// RFC 7541 4.1: an entry's size is its name and value lengths plus 32.
inline constexpr std::uint32_t entry_overhead = 32;

struct huffman_code {
  std::uint32_t code;
  std::uint8_t bits;
};

// RFC 7541 Appendix B, symbols 0 to 255 and EOS (256).
inline constexpr huffman_code huffman_table[257] = {
    {0x1ff8, 13},     {0x7fffd8, 23},   {0xfffffe2, 28},  {0xfffffe3, 28},  {0xfffffe4, 28},
    {0xfffffe5, 28},  {0xfffffe6, 28},  {0xfffffe7, 28},  {0xfffffe8, 28},  {0xffffea, 24},
    {0x3ffffffc, 30}, {0xfffffe9, 28},  {0xfffffea, 28},  {0x3ffffffd, 30}, {0xfffffeb, 28},
    {0xfffffec, 28},  {0xfffffed, 28},  {0xfffffee, 28},  {0xfffffef, 28},  {0xffffff0, 28},
    {0xffffff1, 28},  {0xffffff2, 28},  {0x3ffffffe, 30}, {0xffffff3, 28},  {0xffffff4, 28},
    {0xffffff5, 28},  {0xffffff6, 28},  {0xffffff7, 28},  {0xffffff8, 28},  {0xffffff9, 28},
    {0xffffffa, 28},  {0xffffffb, 28},  {0x14, 6},        {0x3f8, 10},      {0x3f9, 10},
    {0xffa, 12},      {0x1ff9, 13},     {0x15, 6},        {0xf8, 8},        {0x7fa, 11},
    {0x3fa, 10},      {0x3fb, 10},      {0xf9, 8},        {0x7fb, 11},      {0xfa, 8},
    {0x16, 6},        {0x17, 6},        {0x18, 6},        {0x0, 5},         {0x1, 5},
    {0x2, 5},         {0x19, 6},        {0x1a, 6},        {0x1b, 6},        {0x1c, 6},
    {0x1d, 6},        {0x1e, 6},        {0x1f, 6},        {0x5c, 7},        {0xfb, 8},
    {0x7ffc, 15},     {0x20, 6},        {0xffb, 12},      {0x3fc, 10},      {0x1ffa, 13},
    {0x21, 6},        {0x5d, 7},        {0x5e, 7},        {0x5f, 7},        {0x60, 7},
    {0x61, 7},        {0x62, 7},        {0x63, 7},        {0x64, 7},        {0x65, 7},
    {0x66, 7},        {0x67, 7},        {0x68, 7},        {0x69, 7},        {0x6a, 7},
    {0x6b, 7},        {0x6c, 7},        {0x6d, 7},        {0x6e, 7},        {0x6f, 7},
    {0x70, 7},        {0x71, 7},        {0x72, 7},        {0xfc, 8},        {0x73, 7},
    {0xfd, 8},        {0x1ffb, 13},     {0x7fff0, 19},    {0x1ffc, 13},     {0x3ffc, 14},
    {0x22, 6},        {0x7ffd, 15},     {0x3, 5},         {0x23, 6},        {0x4, 5},
    {0x24, 6},        {0x5, 5},         {0x25, 6},        {0x26, 6},        {0x27, 6},
    {0x6, 5},         {0x74, 7},        {0x75, 7},        {0x28, 6},        {0x29, 6},
    {0x2a, 6},        {0x7, 5},         {0x2b, 6},        {0x76, 7},        {0x2c, 6},
    {0x8, 5},         {0x9, 5},         {0x2d, 6},        {0x77, 7},        {0x78, 7},
    {0x79, 7},        {0x7a, 7},        {0x7b, 7},        {0x7ffe, 15},     {0x7fc, 11},
    {0x3ffd, 14},     {0x1ffd, 13},     {0xffffffc, 28},  {0xfffe6, 20},    {0x3fffd2, 22},
    {0xfffe7, 20},    {0xfffe8, 20},    {0x3fffd3, 22},   {0x3fffd4, 22},   {0x3fffd5, 22},
    {0x7fffd9, 23},   {0x3fffd6, 22},   {0x7fffda, 23},   {0x7fffdb, 23},   {0x7fffdc, 23},
    {0x7fffdd, 23},   {0x7fffde, 23},   {0xffffeb, 24},   {0x7fffdf, 23},   {0xffffec, 24},
    {0xffffed, 24},   {0x3fffd7, 22},   {0x7fffe0, 23},   {0xffffee, 24},   {0x7fffe1, 23},
    {0x7fffe2, 23},   {0x7fffe3, 23},   {0x7fffe4, 23},   {0x1fffdc, 21},   {0x3fffd8, 22},
    {0x7fffe5, 23},   {0x3fffd9, 22},   {0x7fffe6, 23},   {0x7fffe7, 23},   {0xffffef, 24},
    {0x3fffda, 22},   {0x1fffdd, 21},   {0xfffe9, 20},    {0x3fffdb, 22},   {0x3fffdc, 22},
    {0x7fffe8, 23},   {0x7fffe9, 23},   {0x1fffde, 21},   {0x7fffea, 23},   {0x3fffdd, 22},
    {0x3fffde, 22},   {0xfffff0, 24},   {0x1fffdf, 21},   {0x3fffdf, 22},   {0x7fffeb, 23},
    {0x7fffec, 23},   {0x1fffe0, 21},   {0x1fffe1, 21},   {0x3fffe0, 22},   {0x1fffe2, 21},
    {0x7fffed, 23},   {0x3fffe1, 22},   {0x7fffee, 23},   {0x7fffef, 23},   {0xfffea, 20},
    {0x3fffe2, 22},   {0x3fffe3, 22},   {0x3fffe4, 22},   {0x7ffff0, 23},   {0x3fffe5, 22},
    {0x3fffe6, 22},   {0x7ffff1, 23},   {0x3ffffe0, 26},  {0x3ffffe1, 26},  {0xfffeb, 20},
    {0x7fff1, 19},    {0x3fffe7, 22},   {0x7ffff2, 23},   {0x3fffe8, 22},   {0x1ffffec, 25},
    {0x3ffffe2, 26},  {0x3ffffe3, 26},  {0x3ffffe4, 26},  {0x7ffffde, 27},  {0x7ffffdf, 27},
    {0x3ffffe5, 26},  {0xfffff1, 24},   {0x1ffffed, 25},  {0x7fff2, 19},    {0x1fffe3, 21},
    {0x3ffffe6, 26},  {0x7ffffe0, 27},  {0x7ffffe1, 27},  {0x3ffffe7, 26},  {0x7ffffe2, 27},
    {0xfffff2, 24},   {0x1fffe4, 21},   {0x1fffe5, 21},   {0x3ffffe8, 26},  {0x3ffffe9, 26},
    {0xffffffd, 28},  {0x7ffffe3, 27},  {0x7ffffe4, 27},  {0x7ffffe5, 27},  {0xfffec, 20},
    {0xfffff3, 24},   {0xfffed, 20},    {0x1fffe6, 21},   {0x3fffe9, 22},   {0x1fffe7, 21},
    {0x1fffe8, 21},   {0x7ffff3, 23},   {0x3fffea, 22},   {0x3fffeb, 22},   {0x1ffffee, 25},
    {0x1ffffef, 25},  {0xfffff4, 24},   {0xfffff5, 24},   {0x3ffffea, 26},  {0x7ffff4, 23},
    {0x3ffffeb, 26},  {0x7ffffe6, 27},  {0x3ffffec, 26},  {0x3ffffed, 26},  {0x7ffffe7, 27},
    {0x7ffffe8, 27},  {0x7ffffe9, 27},  {0x7ffffea, 27},  {0x7ffffeb, 27},  {0xffffffe, 28},
    {0x7ffffec, 27},  {0x7ffffed, 27},  {0x7ffffee, 27},  {0x7ffffef, 27},  {0x7fffff0, 27},
    {0x3ffffee, 26},  {0x3fffffff, 30},
};

struct static_entry {
  std::string_view name, value;
};

// RFC 7541 Appendix A; index i + 1 is static_table[i].
inline constexpr std::size_t static_count = 61;
inline constexpr static_entry static_table[static_count] = {
    {":authority", ""},
    {":method", "GET"},
    {":method", "POST"},
    {":path", "/"},
    {":path", "/index.html"},
    {":scheme", "http"},
    {":scheme", "https"},
    {":status", "200"},
    {":status", "204"},
    {":status", "206"},
    {":status", "304"},
    {":status", "400"},
    {":status", "404"},
    {":status", "500"},
    {"accept-charset", ""},
    {"accept-encoding", "gzip, deflate"},
    {"accept-language", ""},
    {"accept-ranges", ""},
    {"accept", ""},
    {"access-control-allow-origin", ""},
    {"age", ""},
    {"allow", ""},
    {"authorization", ""},
    {"cache-control", ""},
    {"content-disposition", ""},
    {"content-encoding", ""},
    {"content-language", ""},
    {"content-length", ""},
    {"content-location", ""},
    {"content-range", ""},
    {"content-type", ""},
    {"cookie", ""},
    {"date", ""},
    {"etag", ""},
    {"expect", ""},
    {"expires", ""},
    {"from", ""},
    {"host", ""},
    {"if-match", ""},
    {"if-modified-since", ""},
    {"if-none-match", ""},
    {"if-range", ""},
    {"if-unmodified-since", ""},
    {"last-modified", ""},
    {"link", ""},
    {"location", ""},
    {"max-forwards", ""},
    {"proxy-authenticate", ""},
    {"proxy-authorization", ""},
    {"range", ""},
    {"referer", ""},
    {"refresh", ""},
    {"retry-after", ""},
    {"server", ""},
    {"set-cookie", ""},
    {"strict-transport-security", ""},
    {"transfer-encoding", ""},
    {"user-agent", ""},
    {"vary", ""},
    {"via", ""},
    {"www-authenticate", ""},
};

constexpr char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

constexpr bool equal_lower(std::string_view lowered, std::string_view s) noexcept {
  if (lowered.size() != s.size())
    return false;
  for (std::size_t i = 0; i < s.size(); ++i)
    if (lowered[i] != lower(s[i]))
      return false;
  return true;
}

// --- integers (5.1) --------------------------------------------------------------------

constexpr std::size_t integer_size(std::uint32_t v, int prefix) noexcept {
  const std::uint32_t max = (1u << prefix) - 1;
  if (v < max)
    return 1;
  std::size_t n = 1;
  v -= max;
  while (v >= 128) {
    v >>= 7;
    ++n;
  }
  return n + 1;
}

// Writes `v` with an N-bit prefix; `high` holds the representation's bits above the prefix.
constexpr std::size_t encode_integer(std::byte* out, std::uint32_t v, int prefix,
                                     std::uint8_t high) noexcept {
  const std::uint32_t max = (1u << prefix) - 1;
  if (v < max) {
    out[0] = static_cast<std::byte>(high | v);
    return 1;
  }
  out[0] = static_cast<std::byte>(high | max);
  std::size_t n = 1;
  v -= max;
  while (v >= 128) {
    out[n++] = static_cast<std::byte>((v & 0x7f) | 0x80);
    v >>= 7;
  }
  out[n++] = static_cast<std::byte>(v);
  return n;
}

struct integer {
  std::uint32_t value;
  std::size_t used; // octets
};

// At most 5 octets after the prefix are accepted, and the value must fit 32 bits.
constexpr std::expected<integer, error> decode_integer(std::span<const std::byte> in,
                                                       int prefix) noexcept {
  if (in.empty())
    return std::unexpected(error::truncated);
  const std::uint32_t max = (1u << prefix) - 1;
  std::uint64_t v = static_cast<std::uint32_t>(in[0]) & max;
  if (v < max)
    return integer{static_cast<std::uint32_t>(v), 1};
  for (std::size_t i = 1, shift = 0;; ++i, shift += 7) {
    if (i >= in.size())
      return std::unexpected(error::truncated);
    if (i > 5)
      return std::unexpected(error::integer_overflow);
    const auto b = static_cast<std::uint32_t>(in[i]);
    v += static_cast<std::uint64_t>(b & 0x7f) << shift;
    if (v > 0xffffffffu)
      return std::unexpected(error::integer_overflow);
    if ((b & 0x80) == 0)
      return integer{static_cast<std::uint32_t>(v), i + 1};
  }
}

// --- Huffman (5.2, Appendix B) ------------------------------------------------------------

// Octets of the Huffman encoding of `s` (lowercased first when `lowercase`).
constexpr std::size_t huffman_size(std::string_view s, bool lowercase = false) noexcept {
  std::uint64_t bits = 0;
  for (char c : s)
    bits += huffman_table[static_cast<unsigned char>(lowercase ? lower(c) : c)].bits;
  return static_cast<std::size_t>((bits + 7) / 8);
}

// Writes the encoding (padded with EOS's leading ones) and returns its size.
constexpr std::size_t huffman_encode(std::string_view s, std::byte* out,
                                     bool lowercase = false) noexcept {
  std::uint64_t acc = 0;
  int n = 0;
  std::size_t o = 0;
  for (char c : s) {
    const huffman_code h = huffman_table[static_cast<unsigned char>(lowercase ? lower(c) : c)];
    acc = (acc << h.bits) | h.code;
    n += h.bits;
    while (n >= 8) {
      n -= 8;
      out[o++] = static_cast<std::byte>(acc >> n);
    }
  }
  if (n > 0)
    out[o++] = static_cast<std::byte>((acc << (8 - n)) | (0xffu >> n));
  return o;
}

// Decodes `in`, writing at most out.size() octets; returns the decoded length (which may
// exceed out.size(): then only a prefix was written). The whole input is validated.
std::expected<std::size_t, error> huffman_decode(std::span<const std::byte> in,
                                                 std::span<char> out) noexcept;

// --- string literals (5.2) ------------------------------------------------------------------

// Huffman is used when it is no longer than the raw string (and `huffman` allows it), as
// in the examples of Appendix C.
constexpr std::size_t string_size(std::string_view s, bool lowercase = false,
                                  bool huffman = true) noexcept {
  const std::size_t h = huffman_size(s, lowercase);
  const std::size_t len = huffman && h <= s.size() ? h : s.size();
  return integer_size(static_cast<std::uint32_t>(len), 7) + len;
}

constexpr std::size_t encode_string(std::byte* out, std::string_view s, bool lowercase = false,
                                    bool huffman = true) noexcept {
  const std::size_t h = huffman_size(s, lowercase);
  if (huffman && h <= s.size()) {
    const std::size_t n = encode_integer(out, static_cast<std::uint32_t>(h), 7, 0x80);
    return n + huffman_encode(s, out + n, lowercase);
  }
  std::size_t n = encode_integer(out, static_cast<std::uint32_t>(s.size()), 7, 0);
  for (char c : s)
    out[n++] = static_cast<std::byte>(lowercase ? lower(c) : c);
  return n;
}

// --- the static table -------------------------------------------------------------------------

struct table_match {
  std::uint32_t full = 0; // index of an entry with this name and value (0: none)
  std::uint32_t name = 0; // index of an entry with this name (0: none)
};

// `name` is compared lowercased.
constexpr table_match find_static(std::string_view name, std::string_view value) noexcept {
  table_match m;
  for (std::uint32_t i = 0; i < static_count; ++i)
    if (equal_lower(static_table[i].name, name)) {
      if (m.name == 0)
        m.name = i + 1;
      if (static_table[i].value == value)
        return {i + 1, m.name};
    }
  return m;
}

// --- the dynamic table (2.3.2, 4) -------------------------------------------------------------

// A FIFO of entries over caller storage: `bytes` holds the names and values contiguously
// (compacted to the front when the end is reached, at most capacity() octets moved), and
// `slots` one record per entry. capacity() is bytes.size(): no maximum size above it is
// accepted, and slots must hold capacity() / 32 records.
class dynamic_table {
public:
  struct slot {
    std::uint32_t offset, name_size, value_size;
  };
  dynamic_table() noexcept = default;
  dynamic_table(std::span<char> bytes, std::span<slot> slots, std::uint32_t max_size) noexcept
      : bytes_(bytes), slots_(slots),
        max_(max_size < bytes.size() ? max_size : static_cast<std::uint32_t>(bytes.size())) {}

  [[nodiscard]] std::uint32_t capacity() const noexcept {
    return static_cast<std::uint32_t>(bytes_.size());
  }
  [[nodiscard]] std::uint32_t max_size() const noexcept { return max_; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
  [[nodiscard]] std::uint32_t count() const noexcept { return count_; }

  // Entry i (0 is the newest; HPACK index static_count + 1 + i). Views into the storage,
  // valid until the next insert or set_max_size.
  [[nodiscard]] http::field get(std::uint32_t i) const noexcept;
  // Lowers or raises the maximum size (at most capacity()), evicting to fit.
  void set_max_size(std::uint32_t m) noexcept;
  // Adds an entry (the name lowercased when `lowercase`), evicting the oldest to make room;
  // one larger than the maximum empties the table (4.4). Name and value must not point
  // into this table's storage.
  void insert(std::string_view name, std::string_view value, bool lowercase = false) noexcept;
  // Matches against the entries, as for find_static; indices are 1-based within the table.
  [[nodiscard]] table_match find(std::string_view name, std::string_view value) const noexcept;
  // Evicts every entry.
  void clear() noexcept;

private:
  void evict_one() noexcept;
  std::span<char> bytes_;
  std::span<slot> slots_;
  std::uint32_t max_ = 0, size_ = 0, count_ = 0;
  std::uint32_t oldest_ = 0;           // slot index of the oldest entry
  std::uint32_t begin_ = 0, end_ = 0; // live bytes
};

// --- decoder (3, 6) -------------------------------------------------------------------------

struct decode_output {
  // Decoded names and values. The last `table capacity` octets are scratch, used for an
  // entry being inserted when the list no longer fits; fields are kept in the rest.
  std::span<char> bytes;
  std::span<http::field> fields;
  std::uint32_t max_list_size; // sum of name + value + 32 over the fields (RFC 9113 6.5.2)
};

struct decoded {
  std::size_t count = 0;        // fields kept
  std::uint64_t list_size = 0;  // of every field in the block, kept or not
  bool overflow = false;        // fields were dropped: the list, bytes or fields limit
  std::size_t bytes = 0;        // octets of out.bytes the kept fields use (from the start)
};

class decoder {
public:
  decoder() noexcept = default;
  // `settings_max`: SETTINGS_HEADER_TABLE_SIZE in effect (4096 until ours is acknowledged).
  decoder(dynamic_table& t, std::uint32_t settings_max) noexcept : t_(&t), limit_(settings_max) {}
  // A new SETTINGS_HEADER_TABLE_SIZE took effect: a lower one must be acknowledged by a
  // size update at the start of the next block (RFC 7541 4.2).
  void set_settings_max(std::uint32_t m) noexcept;
  std::expected<decoded, error> decode(std::span<const std::byte> block,
                                       const decode_output& out) noexcept;
  [[nodiscard]] const dynamic_table& table() const noexcept { return *t_; }

private:
  dynamic_table* t_ = nullptr;
  std::uint32_t limit_ = 4096;
  bool update_required_ = false;
};

// --- encoder (6) ------------------------------------------------------------------------

enum class indexing : std::uint8_t {
  incremental, // added to the dynamic table (when the encoder has one)
  without,     // literal without indexing
  never,       // never indexed (6.2.3): for values an intermediary must not compress
};

// Encodes fields with names lowercased (HTTP/2 requires it, RFC 9113 8.2.1). Without a
// dynamic table (the default), `incremental` is sent as `without`.
class encoder {
public:
  encoder() noexcept = default;
  // The table starts at its own maximum; one other than the peer decoder's initial
  // maximum (its SETTINGS_HEADER_TABLE_SIZE, 4096 until it says otherwise) is announced
  // in the first block.
  explicit encoder(dynamic_table* t, std::uint32_t peer_initial = 4096) noexcept : t_(t) {
    if (t_ && t_->max_size() != peer_initial) {
      pending_ = true;
      pending_min_ = t_->max_size();
    }
  }
  // The peer's SETTINGS_HEADER_TABLE_SIZE: the table's maximum becomes the smaller of it
  // and the storage, announced at the start of the next block (6.3).
  void set_peer_max(std::uint32_t m) noexcept;
  // An upper bound of what encode writes for this field, and of begin_block.
  static constexpr std::size_t max_field_size(std::string_view name,
                                              std::string_view value) noexcept {
    return 1 + 5 + 5 + name.size() + 5 + value.size();
  }
  static constexpr std::size_t max_begin_size = 12;
  // Starts a block: writes pending table size updates (at most two) into `out`.
  std::size_t begin_block(std::byte* out) noexcept;
  // Writes one field; `out` must hold max_field_size(name, value).
  std::size_t encode(std::byte* out, std::string_view name, std::string_view value,
                     indexing mode = indexing::incremental) noexcept;
  [[nodiscard]] const dynamic_table* table() const noexcept { return t_; }
  // Huffman-codes strings where shorter (the default); off, every string is raw.
  void set_huffman(bool on) noexcept { huffman_ = on; }

private:
  dynamic_table* t_ = nullptr;
  std::uint32_t pending_min_ = 0xffffffff; // smallest maximum since the last block
  bool pending_ = false;
  bool huffman_ = true;
};

} // namespace vtr::http2::hpack
