// IPv4 fragment reassembly for one datagram (RFC 791 3.2, RFC 1122 3.3.2), sans-I/O: the
// caller keys datagrams (source, destination, protocol, ID), owns the buffer and the
// timeout, and feeds fragments in. Policy (decision 0022): overlapping fragments discard the
// whole datagram (RFC 5722 applied to IPv4), exact duplicates are ignored, at most
// `max_ranges` disjoint pieces are tracked, and fragments that contradict each other (two
// different ends, data past the end, a non-final fragment whose length is not a multiple
// of 8) discard the datagram.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace vtr::ip {

class fragment_tracker {
public:
  static constexpr unsigned max_ranges = 8;

  enum class result : std::uint8_t {
    incomplete, // stored (or an exact duplicate); more fragments needed
    complete,   // the whole payload is in the buffer: payload_length() bytes
    overlap,    // overlaps earlier data differently: discard the datagram
    too_big,    // does not fit the buffer: discard the datagram
    too_many_holes,
    inconsistent, // contradicts earlier fragments or RFC 791 rules: discard
  };

  void reset() noexcept { *this = fragment_tracker{}; }

  // Adds the fragment carrying `data` at payload byte `offset`; `more` is the MF flag.
  // `buf` is the reassembly buffer for this datagram's payload.
  result add(std::span<std::byte> buf, std::uint32_t offset, std::span<const std::byte> data,
             bool more) noexcept {
    const auto len = static_cast<std::uint32_t>(data.size());
    const std::uint32_t end = offset + len;
    if (more && (len == 0 || len % 8 != 0))
      return result::inconsistent;
    if (end > buf.size() || end > 65535 - 20)
      return result::too_big;
    if (!more) {
      if (total_known_ && total_ != end)
        return result::inconsistent;
      for (unsigned i = 0; i < count_; ++i)
        if (ranges_[i].end > end)
          return result::inconsistent;
    } else if (total_known_ && end > total_) {
      return result::inconsistent;
    }
    for (unsigned i = 0; i < count_; ++i) {
      const range& r = ranges_[i];
      if (offset < r.end && r.begin < end) {
        if (r.begin == offset && r.end == end && len > 0 &&
            std::memcmp(buf.data() + offset, data.data(), len) == 0)
          return result::incomplete; // exact duplicate
        // A duplicate that is a sub-range of what we have, with the same bytes, is also
        // harmless; anything else rewrites data and is treated as an attack.
        if (offset >= r.begin && end <= r.end && len > 0 &&
            std::memcmp(buf.data() + offset, data.data(), len) == 0)
          return result::incomplete;
        return result::overlap;
      }
    }
    if (!more) {
      total_ = end;
      total_known_ = true;
    }
    if (offset == 0)
      have_first_ = true;
    if (len > 0) {
      // Merge with neighbours that touch the new piece.
      range n{offset, end};
      for (unsigned i = 0; i < count_;) {
        if (ranges_[i].end == n.begin || ranges_[i].begin == n.end) {
          n.begin = ranges_[i].begin < n.begin ? ranges_[i].begin : n.begin;
          n.end = ranges_[i].end > n.end ? ranges_[i].end : n.end;
          ranges_[i] = ranges_[--count_];
        } else {
          ++i;
        }
      }
      if (count_ == max_ranges)
        return result::too_many_holes;
      ranges_[count_++] = n;
      std::memcpy(buf.data() + offset, data.data(), len);
    }
    if (total_known_ &&
        (total_ == 0 || (count_ == 1 && ranges_[0].begin == 0 && ranges_[0].end == total_)))
      return result::complete;
    return result::incomplete;
  }

  [[nodiscard]] std::uint32_t payload_length() const noexcept { return total_; }
  [[nodiscard]] bool have_first() const noexcept { return have_first_; }
  [[nodiscard]] unsigned pieces() const noexcept { return count_; }

private:
  struct range {
    std::uint32_t begin, end;
  };
  range ranges_[max_ranges]{};
  unsigned count_ = 0;
  std::uint32_t total_ = 0;
  bool total_known_ = false;
  bool have_first_ = false;
};

} // namespace vtr::ip
