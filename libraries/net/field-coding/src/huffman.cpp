// Huffman decoding (RFC 7541 5.2, Appendix B; RFC 9204 4.1.2).
#include <vtr/field_coding/huffman.hpp>

namespace vtr::field_coding {

namespace {

// The Huffman code is canonical (codes of one length are consecutive, and each length's
// first code follows the previous length's last), so a symbol is found by comparing the
// next 32 bits, left-justified, with each length's exclusive upper bound.
struct canonical {
  std::uint64_t limit[31]{};  // (first + count) << (32 - length)
  std::uint32_t first[31]{};  // first code of each length
  std::uint16_t offset[31]{}; // index in sym of that first code
  std::uint16_t sym[257]{};   // symbols ordered by length, then code
  std::uint8_t lengths[31]{}; // the lengths in use, ascending
  std::uint8_t length_count = 0;
  bool valid = true;
};

constexpr canonical make_canonical() {
  canonical table;
  std::uint16_t pos = 0;
  std::uint32_t next = 0; // the canonical first code of the current length
  for (int len = 1; len <= 30; ++len) {
    next <<= 1;
    table.offset[len] = pos;
    std::uint32_t count = 0;
    // Symbols of this length, in code order.
    for (std::uint32_t code = next;; ++code) {
      bool found = false;
      for (std::uint16_t s = 0; s < 257; ++s)
        if (huffman_table[s].bits == len && huffman_table[s].code == code) {
          table.sym[pos++] = s;
          ++count;
          found = true;
          break;
        }
      if (!found)
        break;
    }
    std::uint32_t total = 0;
    for (const auto& h : huffman_table)
      total += h.bits == len ? 1 : 0;
    if (total != count)
      table.valid = false; // not consecutive from the canonical first code
    table.first[len] = next;
    table.limit[len] = static_cast<std::uint64_t>(next + count) << (32 - len);
    if (count)
      table.lengths[table.length_count++] = static_cast<std::uint8_t>(len);
    next += count;
  }
  if (pos != 257)
    table.valid = false;
  return table;
}

constexpr canonical huff = make_canonical();
static_assert(huff.valid, "the HPACK Huffman code is canonical");

// The symbol whose code starts the next 8 bits, and that code's length; 0 when the code is
// longer. The printable characters that fields are mostly made of have codes of 5 to 8 bits.
struct short_code {
  std::uint8_t sym, length;
};
struct short_codes {
  short_code at[256]{};
};

constexpr short_codes make_short_codes() {
  short_codes table;
  for (std::uint16_t s = 0; s < 256; ++s) {
    const huffman_code h = huffman_table[s];
    if (h.bits <= 8)
      for (std::uint32_t rest = 0; rest < 1u << (8 - h.bits); ++rest)
        table.at[h.code << (8 - h.bits) | rest] = {static_cast<std::uint8_t>(s), h.bits};
  }
  return table;
}

constexpr short_codes short_huff = make_short_codes();

} // namespace

std::expected<std::size_t, error> huffman_decode(std::span<const std::byte> in,
                                                 std::span<char> out) noexcept {
  std::uint64_t acc = 0; // the low `bits` bits are unread input, those above are spent
  int bits = 0;
  std::size_t i = 0, o = 0;
  for (;;) {
    while (bits <= 56 && i < in.size()) {
      acc = (acc << 8) | static_cast<std::uint8_t>(in[i++]);
      bits += 8;
    }
    // Short codes, until fewer than 8 bits are left or a longer code comes.
    while (bits >= 8) {
      const short_code next = short_huff.at[static_cast<std::uint8_t>(acc >> (bits - 8))];
      if (next.length == 0)
        break;
      if (o < out.size())
        out[o] = static_cast<char>(next.sym);
      ++o;
      bits -= next.length;
    }
    if (bits == 0 && i == in.size())
      break;
    if (bits < 30 && i < in.size())
      continue; // the longest code has 30 bits
    // A longer code, or the last bits: a code of under 8 bits, or padding.
    const std::uint64_t v =
        bits >= 32 ? (acc >> (bits - 32)) & 0xffffffffu : (acc << (32 - bits)) & 0xffffffffu;
    int len = 0;
    for (std::uint8_t k = 0; k < huff.length_count; ++k) {
      const int candidate = huff.lengths[k];
      if (candidate > bits)
        break;
      if (v < huff.limit[candidate]) {
        len = candidate;
        break;
      }
    }
    if (len == 0) {
      // No whole code is left (the input is exhausted: in 30 bits or more a code always
      // matches). What remains is padding: under 8 bits, all ones (5.2).
      if (bits > 7)
        return std::unexpected(error::huffman);
      const std::uint64_t mask = (std::uint64_t{1} << bits) - 1;
      if ((acc & mask) != mask)
        return std::unexpected(error::huffman);
      break;
    }
    const std::uint16_t s =
        huff.sym[huff.offset[len] + static_cast<std::uint32_t>(v >> (32 - len)) - huff.first[len]];
    if (s == 256)
      return std::unexpected(error::huffman); // EOS inside a string
    if (o < out.size())
      out[o] = static_cast<char>(s);
    ++o;
    bits -= len;
  }
  return o;
}

} // namespace vtr::field_coding
