// HPACK decoding, the dynamic table and the encoder (RFC 7541).
#include <cstring>
#include <vtr/http2/hpack.hpp>

namespace vtr::http2::hpack {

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
  canonical c;
  std::uint16_t pos = 0;
  std::uint32_t next = 0; // the canonical first code of the current length
  for (int len = 1; len <= 30; ++len) {
    next <<= 1;
    c.offset[len] = pos;
    std::uint32_t count = 0;
    // Symbols of this length, in code order.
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
      c.valid = false; // not consecutive from the canonical first code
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
static_assert(huff.valid, "the HPACK Huffman code is canonical");

} // namespace

std::expected<std::size_t, error> huffman_decode(std::span<const std::byte> in,
                                                 std::span<char> out) noexcept {
  std::uint64_t acc = 0; // the low n bits are unread input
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
      // No whole code is left (the input is exhausted: with more than 56 bits a code of at
      // most 30 always matches). What remains is padding: under 8 bits, all ones (5.2).
      if (n > 7)
        return std::unexpected(error::huffman);
      const std::uint64_t mask = (std::uint64_t{1} << n) - 1;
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
    n -= len;
    acc &= n == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << n) - 1;
  }
  return o;
}

// --- dynamic table ----------------------------------------------------------------------

http::field dynamic_table::get(std::uint32_t i) const noexcept {
  const auto cap = static_cast<std::uint32_t>(slots_.size());
  const slot& s = slots_[(oldest_ + count_ - 1 - i) % cap];
  const char* p = bytes_.data() + s.offset;
  return {{p, s.name_size}, {p + s.name_size, s.value_size}};
}

void dynamic_table::evict_one() noexcept {
  const slot& s = slots_[oldest_];
  size_ -= s.name_size + s.value_size + entry_overhead;
  begin_ = s.offset + s.name_size + s.value_size;
  oldest_ = (oldest_ + 1) % static_cast<std::uint32_t>(slots_.size());
  if (--count_ == 0)
    begin_ = end_ = oldest_ = 0;
}

void dynamic_table::clear() noexcept {
  while (count_)
    evict_one();
}

void dynamic_table::set_max_size(std::uint32_t m) noexcept {
  max_ = m < capacity() ? m : capacity();
  while (size_ > max_)
    evict_one();
}

void dynamic_table::insert(std::string_view name, std::string_view value, bool lowercase) noexcept {
  const std::uint64_t sz = std::uint64_t{name.size()} + value.size() + entry_overhead;
  if (sz > max_ || slots_.empty()) {
    clear();
    return;
  }
  while (size_ + sz > max_ || count_ == slots_.size())
    evict_one();
  const auto n = static_cast<std::uint32_t>(name.size()),
             v = static_cast<std::uint32_t>(value.size());
  if (end_ + n + v > bytes_.size()) {
    // Compact: the live bytes move to the front (they fit with the new entry: their sizes
    // plus 32 each are at most max_ - sz).
    const std::uint32_t live = end_ - begin_;
    if (live)
      std::memmove(bytes_.data(), bytes_.data() + begin_, live);
    const auto cap = static_cast<std::uint32_t>(slots_.size());
    for (std::uint32_t k = 0; k < count_; ++k)
      slots_[(oldest_ + k) % cap].offset -= begin_;
    begin_ = 0;
    end_ = live;
  }
  char* p = bytes_.data() + end_;
  for (std::uint32_t k = 0; k < n; ++k)
    p[k] = lowercase ? lower(name[k]) : name[k];
  if (v)
    std::memcpy(p + n, value.data(), v);
  const auto cap = static_cast<std::uint32_t>(slots_.size());
  slots_[(oldest_ + count_) % cap] = {end_, n, v};
  ++count_;
  end_ += n + v;
  size_ += static_cast<std::uint32_t>(sz);
}

table_match dynamic_table::find(std::string_view name, std::string_view value) const noexcept {
  table_match m;
  for (std::uint32_t i = 0; i < count_; ++i) {
    const http::field f = get(i);
    if (!equal_lower(f.name, name))
      continue;
    if (m.name == 0)
      m.name = i + 1;
    if (f.value == value)
      return {i + 1, m.name};
  }
  return m;
}

// --- decoder ----------------------------------------------------------------------------

void decoder::set_settings_max(std::uint32_t m) noexcept {
  if (m < t_->max_size())
    update_required_ = true;
  limit_ = m;
}

namespace {

struct string_ref {
  std::span<const std::byte> raw; // the octets as sent
  bool huffman;
};

// Reads a string literal's header and finds its octets.
std::expected<string_ref, error> read_string(std::span<const std::byte> in,
                                             std::size_t& at) noexcept {
  if (at >= in.size())
    return std::unexpected(error::truncated);
  const bool h = (static_cast<std::uint8_t>(in[at]) & 0x80) != 0;
  auto len = decode_integer(in.subspan(at), 7);
  if (!len)
    return std::unexpected(len.error());
  at += len->used;
  if (len->value > in.size() - at)
    return std::unexpected(error::truncated);
  string_ref r{in.subspan(at, len->value), h};
  at += len->value;
  return r;
}

// Decodes a string into `out` (at most out.size() octets written); returns its length.
std::expected<std::size_t, error> decode_string(const string_ref& s, std::span<char> out) noexcept {
  if (s.huffman)
    return huffman_decode(s.raw, out);
  const std::size_t n = s.raw.size() < out.size() ? s.raw.size() : out.size();
  if (n)
    std::memcpy(out.data(), s.raw.data(), n);
  return s.raw.size();
}

} // namespace

std::expected<decoded, error> decoder::decode(std::span<const std::byte> block,
                                              const decode_output& out) noexcept {
  decoded d;
  const std::size_t cap = t_->capacity();
  const std::size_t keep = out.bytes.size() > cap ? out.bytes.size() - cap : 0; // field bytes
  std::size_t pos = 0;  // octets kept in out.bytes
  std::size_t at = 0;   // in block
  bool started = false; // a field representation was seen (size updates only before)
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
  // Records a field: counted always, kept while it fits.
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
    if ((b & 0xe0) == 0x20) { // dynamic table size update (6.3)
      if (started)
        return std::unexpected(error::size_update);
      auto v = decode_integer(block.subspan(at), 5);
      if (!v)
        return std::unexpected(v.error());
      if (v->value > limit_)
        return std::unexpected(error::size_update);
      at += v->used;
      t_->set_max_size(v->value);
      update_required_ = false;
      first = false;
      continue;
    }
    if (first && update_required_)
      return std::unexpected(error::size_update);
    first = false;
    started = true;
    if (b & 0x80) { // indexed field (6.1)
      auto v = decode_integer(block.subspan(at), 7);
      if (!v)
        return std::unexpected(v.error());
      at += v->used;
      http::field f;
      bool st = false;
      if (!lookup(v->value, f, st))
        return std::unexpected(error::bad_index);
      if (st) {
        emit(f.name, f.value);
        continue;
      }
      // A dynamic entry may be evicted later in the block: keep a copy.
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
    // A literal: with incremental indexing (6.2.1), without (6.2.2), never indexed (6.2.3).
    const bool index = (b & 0xc0) == 0x40;
    auto ni = decode_integer(block.subspan(at), index ? 6 : 4);
    if (!ni)
      return std::unexpected(ni.error());
    at += ni->used;
    // Name, then value, decoded into out.bytes at pos (scratch until kept).
    std::span<char> scratch = out.bytes.subspan(pos);
    std::string_view name;
    std::size_t name_len = 0, in_buf = 0; // in_buf: octets of the name in scratch
    bool lost = false;                    // a string longer than the scratch
    if (ni->value != 0) {
      http::field f;
      bool st = false;
      if (!lookup(ni->value, f, st))
        return std::unexpected(error::bad_index);
      name_len = f.name.size();
      if (st) {
        name = f.name;
      } else if (name_len <= scratch.size()) {
        std::memcpy(scratch.data(), f.name.data(), name_len); // the entry may be evicted
        name = {scratch.data(), name_len};
        in_buf = name_len;
      } else {
        lost = true;
      }
    } else {
      auto s = read_string(block, at);
      if (!s)
        return std::unexpected(s.error());
      auto len = decode_string(*s, scratch);
      if (!len)
        return std::unexpected(len.error());
      name_len = *len;
      if (name_len <= scratch.size()) {
        name = {scratch.data(), name_len};
        in_buf = name_len;
      } else {
        lost = true;
      }
    }
    auto vs = read_string(block, at);
    if (!vs)
      return std::unexpected(vs.error());
    std::span<char> vspace = lost ? std::span<char>{} : scratch.subspan(in_buf);
    auto vlen = decode_string(*vs, vspace);
    if (!vlen)
      return std::unexpected(vlen.error());
    if (*vlen > vspace.size())
      lost = true;
    const std::string_view value =
        lost ? std::string_view{} : std::string_view{vspace.data(), *vlen};
    if (!lost && pos + in_buf + *vlen <= keep && !d.overflow) {
      const std::size_t before = d.count;
      emit(name, value);
      if (d.count != before)
        pos += in_buf + *vlen;
    } else {
      d.overflow = true;
      d.list_size += name_len + *vlen + entry_overhead;
    }
    if (index) {
      if (lost || name_len + *vlen + entry_overhead > t_->max_size())
        t_->clear(); // larger than the table: it empties (4.4)
      else
        t_->insert(name, value);
    }
  }
  if (first && update_required_)
    return std::unexpected(error::size_update); // an empty block cannot carry it either
  d.bytes = pos;
  return d;
}

// --- encoder ----------------------------------------------------------------------------

void encoder::set_peer_max(std::uint32_t m) noexcept {
  if (!t_)
    return;
  const std::uint32_t eff = m < t_->capacity() ? m : t_->capacity();
  if (eff == t_->max_size() && !pending_)
    return;
  pending_ = true;
  if (eff < pending_min_)
    pending_min_ = eff;
  t_->set_max_size(eff);
}

std::size_t encoder::begin_block(std::byte* out) noexcept {
  if (!pending_)
    return 0;
  std::size_t n = 0;
  if (pending_min_ < t_->max_size())
    n += encode_integer(out, pending_min_, 5, 0x20);
  n += encode_integer(out + n, t_->max_size(), 5, 0x20);
  pending_ = false;
  pending_min_ = 0xffffffff;
  return n;
}

std::size_t encoder::encode(std::byte* out, std::string_view name, std::string_view value,
                            indexing mode) noexcept {
  const table_match s = find_static(name, value);
  const table_match d = t_ ? t_->find(name, value) : table_match{};
  if (mode != indexing::never) {
    if (s.full)
      return encode_integer(out, s.full, 7, 0x80);
    if (d.full)
      return encode_integer(out, static_cast<std::uint32_t>(static_count) + d.full, 7, 0x80);
  }
  const std::uint32_t name_index =
      s.name ? s.name : (d.name ? static_cast<std::uint32_t>(static_count) + d.name : 0);
  const bool insert = mode == indexing::incremental && t_ != nullptr;
  std::size_t n = 0;
  if (insert)
    n = encode_integer(out, name_index, 6, 0x40);
  else
    n = encode_integer(out, name_index, 4, mode == indexing::never ? 0x10 : 0x00);
  if (name_index == 0)
    n += encode_string(out + n, name, true, huffman_);
  n += encode_string(out + n, value, false, huffman_);
  if (insert)
    t_->insert(name, value, true);
  return n;
}

} // namespace vtr::http2::hpack
