// tcp::receive_buffer, the bytes that wait for a reader, in buffers from a pool.
#include <vtr/tcp/tcp.hpp>

#include <cstring>
#include <new>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// The head of a buffer: the number of its first byte, and how it goes back to its pool.
struct receive_buffer::block {
  block* next;
  release_fn release;
  void* owner;
  seq start;

  [[nodiscard]] std::byte* bytes() noexcept { return reinterpret_cast<std::byte*>(this + 1); }
};

void receive_buffer::take_from(buffer_pool& pool) noexcept {
  VTR_ASSERT(pool.buffer_size() > sizeof(block));
  pool_ = &pool;
}

std::uint32_t receive_buffer::stretch() const noexcept {
  return pool_->buffer_size() - static_cast<std::uint32_t>(sizeof(block));
}

receive_buffer::block* receive_buffer::make(seq start, block* next) noexcept {
  lease taken = pool_->try_acquire();
  if (!taken) [[unlikely]]
    out_of_memory("TCP receive buffer", pool_->buffer_size());
  const lease::raw parts = taken.detach();
  return new (parts.storage) block{next, parts.release, parts.ctx, start};
}

void receive_buffer::give_back(block* b) noexcept {
  b->release(b->owner, reinterpret_cast<std::byte*>(b));
}

// The last known buffer that begins at `at` or before; null when there is none.
receive_buffer::block* receive_buffer::nearest(seq at) const noexcept {
  block* best = tail_; // in order, so before `at`
  for (const range& r : ranges())
    if (r.last->start <= at && (best == nullptr || r.last->start > best->start))
      best = r.last;
  return best;
}

// The buffer for the byte `at`, taken from the pool if there is none yet. `before`: one that
// begins at `at` or before it, or null for the head of the list.
receive_buffer::block* receive_buffer::block_for(block* before, seq at) noexcept {
  const std::uint32_t each = stretch();
  if (before == nullptr) {
    if (head_ == nullptr)
      return head_ = make(at, nullptr);
    if (at < head_->start) {
      const auto ahead = static_cast<std::uint32_t>(head_->start - at);
      return head_ = make(head_->start - (ahead + each - 1) / each * each, head_);
    }
    before = head_;
  }
  while (before->next != nullptr && before->next->start <= at)
    before = before->next;
  const auto past = static_cast<std::uint32_t>(at - before->start);
  if (past < each)
    return before;
  return before->next = make(before->start + past / each * each, before->next);
}

// Copies `d`, which is not empty, to its place. Returns the buffer with the last byte.
receive_buffer::block* receive_buffer::write(seq at, std::span<const std::byte> d) noexcept {
  block* b = nearest(at);
  do {
    b = block_for(b, at);
    const auto offset = static_cast<std::uint32_t>(at - b->start);
    const auto n =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(d.size()), stretch() - offset);
    std::memcpy(b->bytes() + offset, d.data(), n);
    at += n;
    d = d.subspan(n);
  } while (!d.empty());
  return b;
}

void receive_buffer::erase(unsigned i) noexcept {
  for (; i + 1 < range_count_; ++i) // keeps the order of their updates
    ranges_[i] = ranges_[i + 1];
  --range_count_;
}

// Ranges that the bytes in order have reached belong to them.
void receive_buffer::join() noexcept {
  for (unsigned i = 0; i < range_count_;) {
    const range r = ranges_[i];
    if (r.begin > end()) {
      ++i;
      continue;
    }
    if (r.end > end()) {
      size_ = static_cast<std::uint32_t>(r.end - begin_);
      tail_ = r.last;
    }
    erase(i);
    i = 0; // the end moved: one looked at before may begin here
  }
}

void receive_buffer::append(std::span<const std::byte> d) noexcept {
  if (d.empty())
    return;
  tail_ = write(end(), d);
  size_ += static_cast<std::uint32_t>(d.size());
  join();
}

bool receive_buffer::put(seq at, std::span<const std::byte> d, bool keeps_all) noexcept {
  range joined{at, at + static_cast<std::uint32_t>(d.size()), nullptr};
  // What lies here already is not copied again: nothing looks for the middle of a long range.
  bool touches = false;
  for (const range& held : ranges()) {
    touches = touches || (held.begin <= joined.end && joined.begin <= held.end);
    if (held.begin <= at && at < held.end) {
      const auto n = std::min<std::size_t>(d.size(), static_cast<std::uint32_t>(held.end - at));
      d = d.subspan(n);
      at += static_cast<std::uint32_t>(n);
    }
  }
  bool kept = true;
  if (!touches && range_count_ == max_ranges) {
    unsigned far = 0;
    for (unsigned i = 1; i < range_count_; ++i)
      if (ranges_[i].begin > ranges_[far].begin)
        far = i;
    if (keeps_all || joined.begin > ranges_[far].begin)
      return false;
    forget_farthest(far);
    kept = false;
  }
  if (!d.empty())
    joined.last = write(at, d);
  for (unsigned i = 0; i < range_count_;) {
    const range held = ranges_[i];
    if (joined.begin > held.end || held.begin > joined.end) {
      ++i;
      continue;
    }
    if (joined.last == nullptr || held.end > joined.end)
      joined.last = held.last;
    joined.begin = std::min(joined.begin, held.begin);
    joined.end = std::max(joined.end, held.end);
    erase(i);
  }
  ranges_[range_count_++] = joined;
  return kept;
}

// The range at the end of the list, and the buffers that hold nothing else.
void receive_buffer::forget_farthest(unsigned far) noexcept {
  const seq begin = ranges_[far].begin;
  erase(far);
  block* before = nearest(begin);
  block*& rest = before == nullptr ? head_ : before->next;
  for (block* b = rest; b != nullptr;) {
    block* const next = b->next;
    give_back(b);
    b = next;
  }
  rest = nullptr;
}

std::size_t receive_buffer::read(std::span<std::byte> out) noexcept {
  const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(out.size(), size_));
  if (n == 0)
    return 0;
  for (std::uint32_t done = 0; done < n;) {
    block* const b = head_;
    const auto offset = static_cast<std::uint32_t>(begin_ - b->start);
    const std::uint32_t here = std::min(n - done, stretch() - offset);
    std::memcpy(out.data() + done, b->bytes() + offset, here);
    done += here;
    begin_ += here;
    if (offset + here == stretch()) {
      head_ = b->next;
      give_back(b);
    }
  }
  size_ -= n;
  if (size_ != 0)
    return n;
  // Nothing more in order: the buffer that was only partly filled goes too, unless it holds
  // the beginning of a range.
  tail_ = nullptr;
  if (head_ == nullptr)
    return n;
  for (const range& r : ranges())
    if (r.begin < head_->start + stretch())
      return n;
  block* const b = head_;
  head_ = b->next;
  give_back(b);
  return n;
}

void receive_buffer::clear() noexcept {
  while (head_ != nullptr) {
    block* const b = head_;
    head_ = b->next;
    give_back(b);
  }
  tail_ = nullptr;
  begin_ += size_;
  size_ = range_count_ = 0;
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
