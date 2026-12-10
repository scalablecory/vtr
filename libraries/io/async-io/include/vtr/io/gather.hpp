// Gather writes: several byte ranges sent by one stream write (io::gather_write_stream).
//
// The ranges are described by a table kept in a lease, which the write owns like any
// other buffer, so the table outlives the caller's frame until the operation's terminal
// completion (a backend may hand the kernel pointers into it). A range is either bytes
// stored in the lease after the table (add_copy: chunk framing, a CRLF) or borrowed
// memory (add_borrowed), which the caller keeps valid until the write completes, as for
// a borrowed lease. The lease's active region is the table and the stored bytes; the
// bytes to send are what the table lists, from its first unsent range on.
//
// A gather write may take only a prefix (a partial write, as write() may); advance()
// drops what was taken, and write_all_gather (stream_util.hpp) loops until all is sent.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include <vtr/buffer/lease.hpp>

namespace vtr::io {

struct gather_range {
  const std::byte* data = nullptr;
  std::size_t size = 0;
};

class gather {
public:
  static constexpr std::size_t max_ranges = 8;
  // Room after the table a backend may use for its own descriptors of the ranges
  // (struct iovec is two words), aligned by the backend inside it.
  static constexpr std::size_t scratch_size = max_ranges * 2 * sizeof(void*) + alignof(void*);

  struct table {
    std::uint32_t count = 0;
    std::uint32_t first = 0; // ranges before this one have been sent
    gather_range r[max_ranges];
    std::byte scratch[scratch_size];
  };
  static constexpr std::size_t header_size = sizeof(table);

  // Starts an empty gather in `l` (its region is reset); false if `l` cannot hold the
  // table.
  static bool begin(vtr::lease& l) noexcept {
    l.clear();
    if (l.tailroom() < header_size)
      return false;
    const table t{};
    std::memcpy(l.append(static_cast<std::uint32_t>(header_size)).data(), &t, sizeof t);
    return true;
  }
  // Appends a range of bytes copied into the lease after the table.
  static bool add_copy(vtr::lease& l, std::span<const std::byte> s) noexcept {
    if (l.tailroom() < s.size())
      return false;
    table t = read(l);
    if (t.count == max_ranges)
      return false;
    auto dst = l.append(static_cast<std::uint32_t>(s.size()));
    if (!s.empty())
      std::memcpy(dst.data(), s.data(), s.size());
    t.r[t.count++] = {dst.data(), s.size()};
    write(l, t);
    return true;
  }
  // Appends a borrowed range: not copied; valid until the write completes.
  static bool add_borrowed(vtr::lease& l, std::span<const std::byte> s) noexcept {
    table t = read(l);
    if (t.count == max_ranges)
      return false;
    t.r[t.count++] = {s.data(), s.size()};
    write(l, t);
    return true;
  }

  // The table (a copy: the lease's storage carries no alignment guarantee).
  [[nodiscard]] static table read(const vtr::lease& l) noexcept {
    table t;
    std::memcpy(&t, l.bytes().data(), sizeof t);
    return t;
  }
  // Bytes not yet sent.
  [[nodiscard]] static std::size_t remaining(const vtr::lease& l) noexcept {
    const table t = read(l);
    std::size_t n = 0;
    for (std::uint32_t i = t.first; i < t.count; ++i)
      n += t.r[i].size;
    return n;
  }
  // Drops the first `n` unsent bytes (after a write took them).
  static void advance(vtr::lease& l, std::size_t n) noexcept {
    table t = read(l);
    while (n > 0 && t.first < t.count) {
      auto& r = t.r[t.first];
      const std::size_t k = n < r.size ? n : r.size;
      r.data += k;
      r.size -= k;
      n -= k;
      if (r.size == 0)
        ++t.first;
    }
    while (t.first < t.count && t.r[t.first].size == 0)
      ++t.first;
    write(l, t);
  }
  // The scratch area of the table in the lease, for a backend's descriptors.
  [[nodiscard]] static std::span<std::byte> scratch(vtr::lease& l) noexcept {
    return l.bytes().subspan(offsetof(table, scratch), scratch_size);
  }

private:
  static void write(vtr::lease& l, const table& t) noexcept {
    std::memcpy(l.bytes().data(), &t, sizeof t);
  }
};

} // namespace vtr::io
