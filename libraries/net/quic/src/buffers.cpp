// Stream and CRYPTO send and receive rings (decision 0061's overflow rules).
#include <algorithm>
#include <vtr/quic/connection.hpp>

namespace vtr::quic::detail {

std::size_t send_buffer::write(std::span<const std::byte> d) noexcept {
  const std::size_t n = d.size() < room() ? d.size() : room();
  for (std::size_t i = 0; i < n; ++i)
    mem[(end + i) % cap] = d[i];
  end += n;
  return n;
}

bool send_buffer::next_range(std::uint64_t limit, std::size_t max, std::uint64_t& off,
                             std::size_t& len, bool& resend) const noexcept {
  if (max == 0)
    return false;
  // Lost bytes first, skipping any acknowledged since.
  for (const auto& r : lost.ranges()) {
    std::uint64_t lo = r.lo < base ? base : r.lo;
    std::uint64_t hi = r.hi;
    for (const auto& a : acked.ranges()) {
      if (a.lo <= lo && a.hi > lo)
        lo = a.hi;
    }
    for (const auto& a : acked.ranges()) {
      if (a.lo > lo && a.lo < hi)
        hi = a.lo;
    }
    if (lo >= hi)
      continue;
    off = lo;
    len = static_cast<std::size_t>(hi - lo < max ? hi - lo : max);
    resend = true;
    return true;
  }
  const std::uint64_t stop = end < limit ? end : limit;
  if (next >= stop)
    return false;
  off = next;
  len = static_cast<std::size_t>(stop - next < max ? stop - next : max);
  resend = false;
  return true;
}

void send_buffer::sent(std::uint64_t off, std::size_t len, bool resend) noexcept {
  if (resend) {
    // A failed split leaves the range to be sent once more: harmless.
    (void)lost.remove(off, off + len);
    return;
  }
  if (off + len > next)
    next = off + len;
}

bool send_buffer::on_ack(std::uint64_t lo, std::uint64_t hi) noexcept {
  if (hi <= base)
    return true;
  if (lo < base)
    lo = base;
  bool ok = true;
  if (!acked.add(lo, hi)) {
    // No room to remember it: send it again instead (decision 0061), never forget it.
    lost.add_merge(lo, hi);
    ok = false;
  } else {
    (void)lost.remove(lo, hi);
  }
  while (!acked.empty() && acked.front().lo <= base) {
    base = acked.front().hi > base ? acked.front().hi : base;
    acked.remove_below(base);
  }
  lost.remove_below(base);
  return ok;
}

void send_buffer::on_lost(std::uint64_t lo, std::uint64_t hi) noexcept {
  if (hi <= base)
    return;
  if (lo < base)
    lo = base;
  lost.add_merge(lo, hi);
}

void send_buffer::copy_out(std::uint64_t off, std::span<std::byte> dst) const noexcept {
  for (std::size_t i = 0; i < dst.size(); ++i)
    dst[i] = mem[(off + i) % cap];
}

recv_buffer::insert_result recv_buffer::insert(std::uint64_t off,
                                               std::span<const std::byte> d) noexcept {
  std::uint64_t end = off + d.size();
  if (end > read + cap)
    return insert_result::beyond;
  if (end > highest)
    highest = end;
  if (end <= read || d.empty())
    return insert_result::ok;
  std::size_t skip = 0;
  if (off < read) {
    skip = static_cast<std::size_t>(read - off);
    off = read;
  }
  if (!have.add(off, end))
    return insert_result::no_room;
  for (std::size_t i = skip; i < d.size(); ++i)
    mem[(off + (i - skip)) % cap] = d[i];
  return insert_result::ok;
}

std::size_t recv_buffer::contiguous() const noexcept {
  if (have.empty() || have.front().lo > read)
    return 0;
  return static_cast<std::size_t>(have.front().hi - read);
}

std::span<const std::byte> recv_buffer::peek() const noexcept {
  const std::size_t n = contiguous();
  const std::size_t at = static_cast<std::size_t>(read % cap);
  const std::size_t first = n < cap - at ? n : cap - at;
  return std::span<const std::byte>(mem + at, first);
}

void recv_buffer::skip(std::size_t n) noexcept {
  read += n;
  have.remove_below(read);
}

std::size_t recv_buffer::consume(std::span<std::byte> dst) noexcept {
  const std::size_t n = std::min(contiguous(), dst.size());
  for (std::size_t i = 0; i < n; ++i)
    dst[i] = mem[(read + i) % cap];
  skip(n);
  return n;
}

} // namespace vtr::quic::detail
