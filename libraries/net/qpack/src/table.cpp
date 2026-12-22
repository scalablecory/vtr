// QPACK's dynamic table (RFC 9204 3.2).
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/qpack/table.hpp>

namespace vtr::qpack {

dynamic_table::dynamic_table(std::span<char> bytes, std::span<slot> slots) noexcept
    : bytes_(bytes), slots_(slots) {
  VTR_ASSERT(slots.size() >= bytes.size() / entry_overhead);
  VTR_ASSERT(bytes.size() <= 0xffffffffu);
}

const dynamic_table::slot& dynamic_table::slot_of(std::uint64_t absolute) const noexcept {
  const std::uint64_t from_oldest = absolute - first();
  return slots_[static_cast<std::size_t>((oldest_ + from_oldest) % slots_.size())];
}

field_line dynamic_table::get(std::uint64_t absolute) const noexcept {
  const slot& s = slot_of(absolute);
  const char* p = bytes_.data() + s.offset;
  return {{p, s.name_size}, {p + s.name_size, s.value_size}};
}

void dynamic_table::evict_one() noexcept {
  const slot& s = slots_[oldest_];
  size_ -= s.name_size + s.value_size + entry_overhead;
  begin_ = s.offset + s.name_size + s.value_size;
  oldest_ = static_cast<std::uint32_t>((oldest_ + 1) % slots_.size());
  if (--count_ == 0)
    begin_ = end_ = oldest_ = 0;
}

bool dynamic_table::set_capacity(std::uint64_t capacity) noexcept {
  if (capacity > max_capacity())
    return false;
  capacity_ = capacity;
  while (size_ > capacity_)
    evict_one();
  return true;
}

std::uint64_t dynamic_table::evicted_by(std::uint64_t size) const noexcept {
  if (size > capacity_)
    return inserted_ + 1;
  std::uint64_t left = size_;
  std::uint64_t at = first();
  while (left + size > capacity_) {
    const slot& s = slot_of(at);
    left -= s.name_size + s.value_size + entry_overhead;
    ++at;
  }
  return at;
}

bool dynamic_table::insert(std::string_view name, std::string_view value, bool lowercase) noexcept {
  const std::uint64_t sz = entry_size(name, value);
  if (sz > capacity_)
    return false;
  while (size_ + sz > capacity_)
    evict_one();
  // capacity_ <= bytes_.size(), and an entry takes 32 more than its octets: the slots hold
  // every entry that fits.
  const auto n = static_cast<std::uint32_t>(name.size()),
             v = static_cast<std::uint32_t>(value.size());
  if (end_ + std::uint64_t{n} + v > bytes_.size()) {
    // Compact: the live bytes move to the front (they fit with the new entry: their sizes
    // plus 32 each are at most capacity_ - sz).
    const std::uint32_t live = end_ - begin_;
    if (live)
      std::memmove(bytes_.data(), bytes_.data() + begin_, live);
    for (std::uint64_t k = 0; k < count_; ++k)
      slots_[static_cast<std::size_t>((oldest_ + k) % slots_.size())].offset -= begin_;
    begin_ = 0;
    end_ = live;
  }
  char* p = bytes_.data() + end_;
  if (lowercase) {
    for (std::uint32_t k = 0; k < n; ++k)
      p[k] = field_coding::lower(name[k]);
  } else if (n) {
    std::memcpy(p, name.data(), n);
  }
  if (v)
    std::memcpy(p + n, value.data(), v);
  slots_[static_cast<std::size_t>((oldest_ + count_) % slots_.size())] = {end_, n, v};
  ++count_;
  ++inserted_;
  end_ += n + v;
  size_ += sz;
  return true;
}

table_match dynamic_table::find(std::string_view name, std::string_view value, std::uint64_t from,
                                std::uint64_t below) const noexcept {
  table_match m;
  if (from < first())
    from = first();
  if (below > inserted_)
    below = inserted_;
  for (std::uint64_t a = below; a > from; --a) {
    const field_line f = get(a - 1);
    if (!field_coding::equal_lower(f.name, name))
      continue;
    if (m.name == table_match::none)
      m.name = a - 1;
    if (f.value == value) {
      m.full = a - 1;
      return m;
    }
  }
  return m;
}

} // namespace vtr::qpack
