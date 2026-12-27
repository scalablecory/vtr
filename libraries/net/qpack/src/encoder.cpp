// The QPACK encoder (RFC 9204 2.1, 3.2, 4.3 to 4.5).
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>
#include <vtr/qpack/encoder.hpp>

namespace vtr::qpack {

namespace fc = field_coding;

namespace {

using u64 = std::uint64_t;

constexpr u64 nothing = ~u64{0};

} // namespace

encoder::encoder(dynamic_table& table, std::span<section_record> sections) noexcept
    : table_(&table), sections_(sections) {}

std::size_t encoder::configure(std::byte* out_stream, std::uint64_t peer_max_capacity,
                               std::uint64_t peer_blocked_streams) noexcept {
  max_entries_ = peer_max_capacity / entry_overhead;
  peer_blocked_ = peer_blocked_streams;
  if (!table_)
    return 0;
  const u64 capacity =
      peer_max_capacity < table_->max_capacity() ? peer_max_capacity : table_->max_capacity();
  max_insert_ = capacity / 4;
  if (capacity == table_->capacity())
    return 0;
  table_->set_capacity(capacity);
  return fc::encode_integer(out_stream, capacity, 5, 0x20); // 4.3.1
}

u64 encoder::pinned() const noexcept {
  u64 smallest = ric_ ? smallest_ : nothing;
  for (std::size_t i = 0; i < count_; ++i)
    if (sections_[i].smallest < smallest)
      smallest = sections_[i].smallest;
  return smallest;
}

bool encoder::stream_blocked(std::uint64_t stream) const noexcept {
  for (std::size_t i = 0; i < count_; ++i)
    if (sections_[i].stream == stream && sections_[i].required_insert_count > known_)
      return true;
  return false;
}

std::size_t encoder::blocked_streams() const noexcept {
  std::size_t streams = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    if (sections_[i].required_insert_count <= known_)
      continue;
    bool counted = false; // an older record of this stream already blocks
    for (std::size_t k = 0; k < i && !counted; ++k)
      counted =
          sections_[k].stream == sections_[i].stream && sections_[k].required_insert_count > known_;
    if (!counted)
      ++streams;
  }
  return streams;
}

void encoder::begin_section(std::uint64_t stream) noexcept {
  stream_ = stream;
  base_ = table_ ? table_->insert_count() : 0;
  ric_ = 0;
  smallest_ = nothing;
  dynamic_ = table_ && table_->capacity() > 0 && count_ < sections_.size();
  may_block_ = dynamic_ && (stream_blocked(stream) || blocked_streams() < peer_blocked_);
}

void encoder::reference(std::uint64_t absolute) noexcept {
  if (absolute + 1 > ric_)
    ric_ = absolute + 1;
  if (absolute < smallest_)
    smallest_ = absolute;
}

std::size_t encoder::insert(std::byte* out_stream, std::string_view name, std::string_view value,
                            std::uint64_t static_name) noexcept {
  std::size_t n = 0;
  if (static_name != table_match::none) { // Insert with Name Reference, static (4.3.2)
    n = fc::encode_integer(out_stream, static_name, 6, 0xc0);
  } else { // Insert with Literal Name (4.3.3): 01H
    n = fc::encode_string<5>(out_stream, name, true, huffman_);
    out_stream[0] |= std::byte{0x40};
  }
  n += fc::encode_string<7>(out_stream + n, value, false, huffman_);
  table_->insert(name, value, true);
  ++stats_.inserts;
  return n;
}

written encoder::encode(std::byte* out_section, std::byte* out_stream, std::string_view name,
                        std::string_view value, indexing mode) noexcept {
  written result;
  const table_match st = find_static(name, value);
  if (st.full != table_match::none) { // Indexed Field Line, static (4.5.2)
    result.section = fc::encode_integer(out_section, st.full, 6, 0xc0);
    return result;
  }
  const bool never = mode == indexing::never;
  u64 dynamic_name = table_match::none;
  if (dynamic_ && !never) {
    const u64 below = may_block_ ? table_->insert_count() : known_;
    const table_match dm = table_->find(name, value, table_->first(), below);
    if (dm.full == table_match::none && mode == indexing::incremental) {
      const u64 size = entry_size(name, value);
      const u64 evicts_to = table_->evicted_by(size);
      // RFC 9204 2.1.1: an entry is evictable once its insertion is acknowledged (below
      // the Known Received Count) and no unacknowledged section references it (pinned).
      if (size <= max_insert_ && evicts_to <= pinned() && evicts_to <= known_) {
        result.stream = insert(out_stream, name, value, st.name);
        if (may_block_) {
          reference(table_->insert_count() - 1);
          result.section = fc::encode_integer(out_section, table_->insert_count() - 1 - base_, 4,
                                              0x10); // post-base (4.5.3)
          return result;
        }
      }
    } else if (dm.full != table_match::none) {
      reference(dm.full);
      result.section = dm.full < base_
                           ? fc::encode_integer(out_section, base_ - 1 - dm.full, 6, 0x80)
                           : fc::encode_integer(out_section, dm.full - base_, 4, 0x10);
      return result;
    }
    if (st.name == table_match::none) {
      // The insertion above may have evicted the entry found: look again.
      const table_match again = table_->find(name, {}, table_->first(), below);
      dynamic_name = again.name;
    }
  }
  std::size_t n = 0;
  if (st.name != table_match::none) { // with a static name reference (4.5.4): 01N1
    n = fc::encode_integer(out_section, st.name, 4, never ? 0x70 : 0x50);
  } else if (dynamic_name != table_match::none) {
    reference(dynamic_name);
    n = dynamic_name < base_
            ? fc::encode_integer(out_section, base_ - 1 - dynamic_name, 4, 0x40) // 01N0
            : fc::encode_integer(out_section, dynamic_name - base_, 3, 0x00);    // 0000N
  } else { // with a literal name (4.5.6): 001NH
    n = fc::encode_string<3>(out_section, name, true, huffman_);
    out_section[0] |= std::byte{static_cast<std::uint8_t>(never ? 0x30 : 0x20)};
  }
  n += fc::encode_string<7>(out_section + n, value, false, huffman_);
  result.section = n;
  return result;
}

std::size_t encoder::end_section(std::byte* out) noexcept {
  ++stats_.sections;
  if (table_ && table_->capacity() > 0 && !dynamic_)
    ++stats_.static_only;
  if (ric_ == 0) {
    out[0] = std::byte{0};
    out[1] = std::byte{0};
    return 2;
  }
  // 4.5.1.1: the Required Insert Count modulo twice the peer's most entries, plus one.
  std::size_t n = fc::encode_integer(out, ric_ % (2 * max_entries_) + 1, 8, 0);
  if (base_ >= ric_) // 4.5.1.2: S = 0, Delta Base = Base - RIC
    n += fc::encode_integer(out + n, base_ - ric_, 7, 0);
  else // S = 1, Delta Base = RIC - Base - 1
    n += fc::encode_integer(out + n, ric_ - base_ - 1, 7, 0x80);
  if (ric_ > known_)
    ++stats_.blocking;
  sections_[count_++] = {.stream = stream_, .required_insert_count = ric_, .smallest = smallest_};
  return n;
}

void encoder::remove(std::size_t index) noexcept {
  for (std::size_t i = index + 1; i < count_; ++i)
    sections_[i - 1] = sections_[i];
  --count_;
}

std::expected<std::size_t, error>
encoder::on_decoder_stream(std::span<const std::byte> in) noexcept {
  std::size_t done = 0;
  while (done < in.size()) {
    const auto first = static_cast<std::uint8_t>(in[done]);
    const int prefix = (first & 0x80) ? 7 : 6;
    const auto v = fc::decode_integer<u64>(in.subspan(done), prefix);
    if (!v) {
      if (v.error() == fc::error::truncated)
        break;
      return std::unexpected(error::decoder_stream_error);
    }
    if (first & 0x80) { // Section Acknowledgment (4.4.1): the stream's oldest section
      std::size_t i = 0;
      while (i < count_ && sections_[i].stream != v->value)
        ++i;
      if (i == count_)
        return std::unexpected(error::decoder_stream_error);
      if (sections_[i].required_insert_count > known_)
        known_ = sections_[i].required_insert_count;
      remove(i);
    } else if (first & 0x40) { // Stream Cancellation (4.4.2)
      for (std::size_t i = count_; i > 0; --i)
        if (sections_[i - 1].stream == v->value)
          remove(i - 1);
    } else { // Insert Count Increment (4.4.3)
      const u64 sent = table_ ? table_->insert_count() : 0;
      if (v->value == 0 || v->value > sent - known_)
        return std::unexpected(error::decoder_stream_error);
      known_ += v->value;
    }
    done += v->used;
  }
  return done;
}

} // namespace vtr::qpack
