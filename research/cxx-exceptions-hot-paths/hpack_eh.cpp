// Exceptions variant of the HPACK decoder: src/hpack.cpp (498d85e8) with each
// `return std::unexpected(e)` a throw and each `if (!r) return std::unexpected(r.error())`
// gone. The canonical Huffman table is rebuilt here (it is internal to hpack.cpp).
#include "hpack_eh.hpp"

#include <cstring>

namespace vtr::http2::hpack::eh_proto {
namespace {

[[noreturn, gnu::cold, gnu::noinline]] void fail(error e) { throw hpack_failure{e}; }

struct canonical {
  std::uint64_t limit[31]{};
  std::uint32_t first[31]{};
  std::uint16_t offset[31]{};
  std::uint16_t sym[257]{};
  std::uint8_t lengths[31]{};
  std::uint8_t length_count = 0;
  bool valid = true;
};

constexpr canonical make_canonical() {
  canonical c;
  std::uint16_t pos = 0;
  std::uint32_t next = 0;
  for (int len = 1; len <= 30; ++len) {
    next <<= 1;
    c.offset[len] = pos;
    std::uint32_t count = 0;
    for (std::uint32_t code = next;; ++code) {
      bool found = false;
      for (std::uint16_t s = 0; s < 257; ++s)
        if (huffman_table[s].bits == len && huffman_table[s].code == code) {
          c.sym[pos++] = s;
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
      c.valid = false;
    c.first[len] = next;
    c.limit[len] = static_cast<std::uint64_t>(next + count) << (32 - len);
    if (count)
      c.lengths[c.length_count++] = static_cast<std::uint8_t>(len);
    next += count;
  }
  if (pos != 257)
    c.valid = false;
  return c;
}

constexpr canonical huff = make_canonical();
static_assert(huff.valid);

// hpack.hpp's decode_integer, throwing.
constexpr integer decode_integer(std::span<const std::byte> in, int prefix) {
  if (in.empty())
    fail(error::truncated);
  const std::uint32_t max = (1u << prefix) - 1;
  std::uint64_t v = static_cast<std::uint32_t>(in[0]) & max;
  if (v < max)
    return integer{static_cast<std::uint32_t>(v), 1};
  for (std::size_t i = 1, shift = 0;; ++i, shift += 7) {
    if (i >= in.size())
      fail(error::truncated);
    if (i > 5)
      fail(error::integer_overflow);
    const auto b = static_cast<std::uint32_t>(in[i]);
    v += static_cast<std::uint64_t>(b & 0x7f) << shift;
    if (v > 0xffffffffu)
      fail(error::integer_overflow);
    if ((b & 0x80) == 0)
      return integer{static_cast<std::uint32_t>(v), i + 1};
  }
}

struct string_ref {
  std::span<const std::byte> raw;
  bool huffman;
};

string_ref read_string(std::span<const std::byte> in, std::size_t& at) {
  if (at >= in.size())
    fail(error::truncated);
  const bool h = (static_cast<std::uint8_t>(in[at]) & 0x80) != 0;
  const integer len = decode_integer(in.subspan(at), 7);
  at += len.used;
  if (len.value > in.size() - at)
    fail(error::truncated);
  string_ref r{in.subspan(at, len.value), h};
  at += len.value;
  return r;
}

std::size_t decode_string(const string_ref& s, std::span<char> out) {
  if (s.huffman)
    return huffman_decode(s.raw, out);
  const std::size_t n = s.raw.size() < out.size() ? s.raw.size() : out.size();
  if (n)
    std::memcpy(out.data(), s.raw.data(), n);
  return s.raw.size();
}

} // namespace

std::size_t huffman_decode(std::span<const std::byte> in, std::span<char> out) {
  std::uint64_t acc = 0;
  int n = 0;
  std::size_t i = 0, o = 0;
  for (;;) {
    while (n <= 56 && i < in.size()) {
      acc = (acc << 8) | static_cast<std::uint8_t>(in[i++]);
      n += 8;
    }
    if (n == 0)
      break;
    const std::uint64_t v =
        n >= 32 ? (acc >> (n - 32)) & 0xffffffffu : (acc << (32 - n)) & 0xffffffffu;
    int len = 0;
    for (std::uint8_t k = 0; k < huff.length_count; ++k) {
      const int l = huff.lengths[k];
      if (l > n)
        break;
      if (v < huff.limit[l]) {
        len = l;
        break;
      }
    }
    if (len == 0) {
      if (n > 7)
        fail(error::huffman);
      const std::uint64_t mask = (std::uint64_t{1} << n) - 1;
      if ((acc & mask) != mask)
        fail(error::huffman);
      break;
    }
    const std::uint16_t s =
        huff.sym[huff.offset[len] + static_cast<std::uint32_t>(v >> (32 - len)) - huff.first[len]];
    if (s == 256)
      fail(error::huffman);
    if (o < out.size())
      out[o] = static_cast<char>(s);
    ++o;
    n -= len;
    acc &= n == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << n) - 1;
  }
  return o;
}

decoded decoder::decode(std::span<const std::byte> block, const decode_output& out) {
  decoded d;
  const std::size_t cap = t_->capacity();
  const std::size_t keep = out.bytes.size() > cap ? out.bytes.size() - cap : 0;
  std::size_t pos = 0;
  std::size_t at = 0;
  bool started = false;
  bool first = true;

  const auto lookup = [&](std::uint32_t idx, http::field& f, bool& is_static) -> bool {
    if (idx == 0)
      return false;
    if (idx <= static_count) {
      f = {static_table[idx - 1].name, static_table[idx - 1].value};
      is_static = true;
      return true;
    }
    if (idx - static_count > t_->count())
      return false;
    f = t_->get(idx - static_cast<std::uint32_t>(static_count) - 1);
    is_static = false;
    return true;
  };
  const auto emit = [&](std::string_view name, std::string_view value) {
    d.list_size += name.size() + value.size() + entry_overhead;
    if (d.overflow || d.list_size > out.max_list_size || d.count == out.fields.size()) {
      d.overflow = true;
      return;
    }
    out.fields[d.count++] = {name, value};
  };

  while (at < block.size()) {
    const auto b = static_cast<std::uint8_t>(block[at]);
    if ((b & 0xe0) == 0x20) {
      if (started)
        fail(error::size_update);
      const integer v = decode_integer(block.subspan(at), 5);
      if (v.value > limit_)
        fail(error::size_update);
      at += v.used;
      t_->set_max_size(v.value);
      update_required_ = false;
      first = false;
      continue;
    }
    if (first && update_required_)
      fail(error::size_update);
    first = false;
    started = true;
    if (b & 0x80) {
      const integer v = decode_integer(block.subspan(at), 7);
      at += v.used;
      http::field f;
      bool st = false;
      if (!lookup(v.value, f, st))
        fail(error::bad_index);
      if (st) {
        emit(f.name, f.value);
        continue;
      }
      const std::size_t n = f.name.size() + f.value.size();
      if (pos + n <= keep && !d.overflow) {
        char* p = out.bytes.data() + pos;
        std::memcpy(p, f.name.data(), f.name.size());
        if (!f.value.empty())
          std::memcpy(p + f.name.size(), f.value.data(), f.value.size());
        const std::size_t before = d.count;
        emit({p, f.name.size()}, {p + f.name.size(), f.value.size()});
        if (d.count != before)
          pos += n;
      } else {
        d.overflow = true;
        d.list_size += n + entry_overhead;
      }
      continue;
    }
    const bool index = (b & 0xc0) == 0x40;
    const integer ni = decode_integer(block.subspan(at), index ? 6 : 4);
    at += ni.used;
    std::span<char> scratch = out.bytes.subspan(pos);
    std::string_view name;
    std::size_t name_len = 0, in_buf = 0;
    bool lost = false;
    if (ni.value != 0) {
      http::field f;
      bool st = false;
      if (!lookup(ni.value, f, st))
        fail(error::bad_index);
      name_len = f.name.size();
      if (st) {
        name = f.name;
      } else if (name_len <= scratch.size()) {
        std::memcpy(scratch.data(), f.name.data(), name_len);
        name = {scratch.data(), name_len};
        in_buf = name_len;
      } else {
        lost = true;
      }
    } else {
      const string_ref s = read_string(block, at);
      name_len = decode_string(s, scratch);
      if (name_len <= scratch.size()) {
        name = {scratch.data(), name_len};
        in_buf = name_len;
      } else {
        lost = true;
      }
    }
    const string_ref vs = read_string(block, at);
    std::span<char> vspace = lost ? std::span<char>{} : scratch.subspan(in_buf);
    const std::size_t vlen = decode_string(vs, vspace);
    if (vlen > vspace.size())
      lost = true;
    const std::string_view value =
        lost ? std::string_view{} : std::string_view{vspace.data(), vlen};
    if (!lost && pos + in_buf + vlen <= keep && !d.overflow) {
      const std::size_t before = d.count;
      emit(name, value);
      if (d.count != before)
        pos += in_buf + vlen;
    } else {
      d.overflow = true;
      d.list_size += name_len + vlen + entry_overhead;
    }
    if (index) {
      if (lost || name_len + vlen + entry_overhead > t_->max_size())
        t_->clear();
      else
        t_->insert(name, value);
    }
  }
  if (first && update_required_)
    fail(error::size_update);
  d.bytes = pos;
  return d;
}

} // namespace vtr::http2::hpack::eh_proto
