// HPACK decoding, the dynamic table and the encoder (RFC 7541).
#include <cstring>
#include <vtr/http2/hpack.hpp>

namespace vtr::http2::hpack {

using field_coding::encode_integer;
using field_coding::encode_string;
using field_coding::equal_lower;
using field_coding::lower;

namespace {

// HPACK's error for a primitive's: the same values (hpack.hpp orders them so).
constexpr error from_coding(field_coding::error e) noexcept { return static_cast<error>(e); }
static_assert(from_coding(field_coding::error::truncated) == error::truncated);
static_assert(from_coding(field_coding::error::integer_overflow) == error::integer_overflow);
static_assert(from_coding(field_coding::error::huffman) == error::huffman);

} // namespace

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

dynamic_table::~dynamic_table() {
  if (!growing_)
    return;
  if (!bytes_.empty())
    give_block(bytes_.data(), bytes_.size());
  if (!slots_.empty())
    give_block(slots_.data(), slots_.size() * sizeof(slot));
}

void* dynamic_table::take_block(std::size_t bytes) const noexcept {
  return memory_ != nullptr ? memory_->take(memory_->ctx, bytes, alignof(slot))
                            : alloc::default_take(nullptr, bytes, alignof(slot));
}

void dynamic_table::give_block(void* block, std::size_t bytes) const noexcept {
  if (memory_ != nullptr)
    memory_->give(memory_->ctx, block, bytes, alignof(slot));
  else
    alloc::default_give(nullptr, block, bytes, alignof(slot));
}

bool dynamic_table::grow(std::uint32_t bytes) noexcept {
  // Each doubles from a first size, at most to what max_ can use: max_ octets of names and
  // values, max_ / 32 entries.
  const auto doubled = [](std::size_t have, std::size_t first, std::size_t need, std::size_t most) {
    std::size_t n = have == 0 ? first : have;
    while (n < need)
      n *= 2;
    return n < most ? n : most;
  };
  const std::uint32_t live = end_ - begin_;
  if (bytes > bytes_.size()) {
    const std::size_t size = doubled(bytes_.size(), 256, bytes, max_);
    auto* p = static_cast<char*>(take_block(size));
    if (p == nullptr)
      return false;
    if (live)
      std::memcpy(p, bytes_.data() + begin_, live);
    const auto cap = static_cast<std::uint32_t>(slots_.size());
    for (std::uint32_t k = 0; k < count_; ++k)
      slots_[(oldest_ + k) % cap].offset -= begin_;
    if (!bytes_.empty())
      give_block(bytes_.data(), bytes_.size());
    bytes_ = {p, size};
    begin_ = 0;
    end_ = live;
  }
  if (count_ == slots_.size()) {
    const std::size_t n = doubled(slots_.size(), 8, count_ + std::size_t{1}, max_ / entry_overhead);
    auto* p = static_cast<slot*>(take_block(n * sizeof(slot)));
    if (p == nullptr)
      return false;
    for (std::uint32_t k = 0; k < count_; ++k) // oldest first, from index 0
      p[k] = slots_[(oldest_ + k) % slots_.size()];
    if (!slots_.empty())
      give_block(slots_.data(), slots_.size() * sizeof(slot));
    slots_ = {p, n};
    oldest_ = 0;
  }
  return true;
}

bool dynamic_table::insert(std::string_view name, std::string_view value, bool lowercase) noexcept {
  const std::uint64_t sz = std::uint64_t{name.size()} + value.size() + entry_overhead;
  if (sz > max_ || (slots_.empty() && !growing_)) {
    clear();
    return true;
  }
  while (size_ + sz > max_ || (count_ == slots_.size() && !growing_))
    evict_one();
  const auto n = static_cast<std::uint32_t>(name.size()),
             v = static_cast<std::uint32_t>(value.size());
  if (growing_ && (end_ - begin_ + n + v > bytes_.size() || count_ == slots_.size()) &&
      !grow(end_ - begin_ + n + v))
    return false;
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
  return true;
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

using field_coding::decode_integer;
using field_coding::decode_string;
using field_coding::read_string;

bool decoder::lookup(std::uint32_t index, http::field& out, bool& out_static) const noexcept {
  if (index == 0)
    return false;
  if (index <= static_count) {
    out = {static_table[index - 1].name, static_table[index - 1].value};
    out_static = true;
    return true;
  }
  if (index - static_count > t_->count())
    return false;
  out = t_->get(index - static_cast<std::uint32_t>(static_count) - 1);
  out_static = false;
  return true;
}

std::expected<decoded, error> decoder::decode(std::span<const std::byte> block,
                                              const decode_output& out) noexcept {
  decoded d;
  const std::size_t keep = out.bytes.size(); // field bytes
  std::size_t pos = 0;                       // octets kept in out.bytes
  std::size_t at = 0;                        // in block
  bool started = false; // a field representation was seen (size updates only before)
  bool first = true;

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
        return std::unexpected(from_coding(v.error()));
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
        return std::unexpected(from_coding(v.error()));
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
        if (!f.name.empty()) // a table that grows has no octets while all its entries are empty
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
      return std::unexpected(from_coding(ni.error()));
    at += ni->used;
    // Name, then value, decoded into out.bytes at pos (scratch until kept).
    std::span<char> scratch = out.bytes.subspan(pos);
    std::string_view name;
    std::size_t name_len = 0, in_buf = 0; // in_buf: octets of the name in scratch
    bool lost = false;                    // a string longer than the scratch
    http::field named;                    // an indexed name's entry (lost: decoded again)
    field_coding::string_ref name_ref{};  // a literal name, as sent
    if (ni->value != 0) {
      bool st = false;
      if (!lookup(ni->value, named, st))
        return std::unexpected(error::bad_index);
      name_len = named.name.size();
      if (st) {
        name = named.name;
      } else if (name_len <= scratch.size()) {
        if (name_len != 0)
          std::memcpy(scratch.data(), named.name.data(), name_len); // the entry may be evicted
        name = {scratch.data(), name_len};
        in_buf = name_len;
      } else {
        lost = true;
      }
    } else {
      auto s = read_string(block, at);
      if (!s)
        return std::unexpected(from_coding(s.error()));
      name_ref = *s;
      auto len = decode_string(*s, scratch);
      if (!len)
        return std::unexpected(from_coding(len.error()));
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
      return std::unexpected(from_coding(vs.error()));
    std::span<char> vspace = lost ? std::span<char>{} : scratch.subspan(in_buf);
    auto vlen = decode_string(*vs, vspace);
    if (!vlen)
      return std::unexpected(from_coding(vlen.error()));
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
      if (name_len + *vlen + entry_overhead > t_->max_size())
        t_->clear(); // larger than the table: it empties (4.4)
      else if (!lost ? !t_->insert(name, value)
                     : !insert_again(ni->value != 0 ? &named : nullptr, name_ref, *vs, name_len,
                                     *vlen))
        return std::unexpected(error::no_memory);
    }
  }
  if (first && update_required_)
    return std::unexpected(error::size_update); // an empty block cannot carry it either
  d.bytes = pos;
  return d;
}

bool decoder::insert_again(const http::field* indexed, const field_coding::string_ref& name,
                           const field_coding::string_ref& value, std::size_t name_size,
                           std::size_t value_size) noexcept {
  const std::size_t size = name_size + value_size > 0 ? name_size + value_size : 1;
  auto* p = static_cast<char*>(t_->take_block(size));
  if (p == nullptr)
    return false;
  if (indexed == nullptr)
    (void)decode_string(name, {p, name_size}); // decoded once already: it fits and is valid
  else if (name_size != 0)
    std::memcpy(p, indexed->name.data(), name_size);
  (void)decode_string(value, {p + name_size, value_size});
  const bool kept = t_->insert({p, name_size}, {p + name_size, value_size});
  t_->give_block(p, size);
  return kept;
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
