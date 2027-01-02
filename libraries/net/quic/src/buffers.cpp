// Stream and CRYPTO send and receive rings (decision 0063's overflow rules).
#include <algorithm>
#include <utility>
#include <vtr/quic/connection.hpp>

namespace vtr::quic::detail {

namespace {

// Copies between a ring of `cap` bytes, from stream offset `off` on, and memory outside it: in
// two pieces where the ring wraps. At most `cap` bytes, and `cap` is not zero unless none.
void copy_to_ring(std::byte* mem, std::uint32_t cap, std::uint64_t off,
                  std::span<const std::byte> from) noexcept {
  if (from.empty())
    return;
  const auto at = static_cast<std::size_t>(off % cap);
  const std::size_t first = std::min<std::size_t>(from.size(), cap - at);
  std::copy_n(from.data(), first, mem + at);
  std::copy_n(from.data() + first, from.size() - first, mem);
}
void copy_from_ring(const std::byte* mem, std::uint32_t cap, std::uint64_t off,
                    std::span<std::byte> to) noexcept {
  if (to.empty())
    return;
  const auto at = static_cast<std::size_t>(off % cap);
  const std::size_t first = std::min<std::size_t>(to.size(), cap - at);
  std::copy_n(mem + at, first, to.data());
  std::copy_n(mem, to.size() - first, to.data() + first);
}

} // namespace

std::size_t send_buffer::write(std::span<const std::byte> d) noexcept {
  const std::size_t n = d.size() < room() ? d.size() : room();
  copy_to_ring(mem, cap, end, d.first(n));
  end += n;
  return n;
}

void send_buffer::move_to(std::byte* m, std::uint32_t c) noexcept {
  for (std::uint64_t at = base; at < end;) { // piece by piece of the new ring
    const auto to = static_cast<std::size_t>(at % c);
    const std::size_t n = std::min<std::size_t>(static_cast<std::size_t>(end - at), c - to);
    copy_out(at, std::span(m + to, n));
    at += n;
  }
  mem = m;
  cap = c;
}

void stream_slot::grow(buffer_pool& rings, std::size_t packet) noexcept {
  if (large || tx.base < tx.cap || tx.end - tx.next >= packet || !rings.can_lend())
    return;
  vtr::lease ring = rings.try_acquire();
  if (ring.capacity() <= tx.cap) // none, or none larger
    return;
  if (lent.empty() && tx.mem != nullptr)
    own_ring = {tx.mem, tx.cap};
  tx.move_to(ring.storage(), ring.capacity());
  lent = std::move(ring);
  large = true;
  small = false;
}

void stream_slot::shrink() noexcept {
  if (lent.empty())
    return;
  if (own_ring.empty())
    return drop_send_ring();
  tx.reset(own_ring.data(), static_cast<std::uint32_t>(own_ring.size()));
  own_ring = {};
  large = false;
  lent.reset();
}

void stream_slot::clear() noexcept {
  shrink();
  std::byte* const send = tx.mem;
  std::byte* const receive = rx_ring.empty() ? rx.mem : nullptr;
  const std::uint32_t send_cap = tx.cap, receive_cap = rx.cap;
  *this = stream_slot{};
  tx.reset(send, send_cap);
  rx.reset(receive, receive_cap);
}

bool stream_slot::take_send_ring(vtr::lease ring) noexcept {
  if (ring.empty())
    return false;
  lent = std::move(ring);
  tx.mem = lent.storage();
  tx.cap = lent.capacity();
  return true;
}

void stream_slot::drop_send_ring() noexcept {
  if (lent.empty() || !own_ring.empty())
    return;
  tx.mem = nullptr;
  tx.cap = rx.cap; // rings on demand: both directions' are of one size
  large = small = false;
  lent.reset();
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
    // No room to remember it: send it again instead (decision 0063), never forget it.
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
  copy_from_ring(mem, cap, off, dst);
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
  if (mem == nullptr)
    return insert_result::no_ring;
  std::size_t skip = 0;
  if (off < read) {
    skip = static_cast<std::size_t>(read - off);
    off = read;
  }
  // The last range is for bytes in order: refused, they would be so each time they came again.
  const bool keeps_one = off > read && contiguous() == 0;
  if (!have.add(off, end, keeps_one ? buffer_ranges - 1 : buffer_ranges))
    return insert_result::no_room;
  copy_to_ring(mem, cap, off, d.subspan(skip));
  return insert_result::ok;
}

std::size_t recv_buffer::contiguous() const noexcept {
  if (have.empty() || have.front().lo > read)
    return 0;
  return static_cast<std::size_t>(have.front().hi - read);
}

std::span<const std::byte> recv_buffer::peek() const noexcept {
  const std::size_t n = contiguous();
  if (n == 0)
    return {}; // there may be no ring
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
  copy_from_ring(mem, cap, read, dst.first(n));
  skip(n);
  return n;
}

} // namespace vtr::quic::detail
