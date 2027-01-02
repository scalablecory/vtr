// tcp::receive_buffer, the bytes that wait for a reader, in buffers from a pool.
#include <vtr/tcp/tcp.hpp>

#include <cstring>
#include <new>
#include <vtr/allocators/pages.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// The head of a buffer: the number of its first byte, and how it goes back to its pool.
struct receive_buffer::block {
  block* next;
  release_fn release;
  void* owner;
  seq start;
  std::uint32_t room;        // the numbers that it is for, from `start` on
  std::uint32_t capacity;    // the bytes that it has memory for; more than `room` after gather()
  std::uint32_t holders = 1; // the list, and the leases that take() gave

  [[nodiscard]] std::byte* bytes() noexcept { return reinterpret_cast<std::byte*>(this + 1); }
  // For the list and for a lease's end.
  static void let_go(void* of, std::byte*) noexcept {
    block* const b = static_cast<block*>(of);
    if (--b->holders == 0)
      b->release(b->owner, reinterpret_cast<std::byte*>(b));
  }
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
  const std::uint32_t each = stretch();
  // The one behind may lie off this one's grid, after a gather().
  const std::uint32_t room =
      next == nullptr ? each : std::min(each, static_cast<std::uint32_t>(next->start - start));
  return new (parts.storage) block{next, parts.release, parts.ctx, start, room, each};
}

// The pages that a buffer with room for `bytes` takes.
std::size_t receive_buffer::in_pages(std::uint32_t bytes) noexcept {
  constexpr std::size_t page = 4096;
  return (sizeof(block) + bytes + page - 1) / page * page;
}

// A buffer from the pages: for more than the pool's hold, or for less.
receive_buffer::block* receive_buffer::make_large(seq start, block* next,
                                                  std::uint32_t bytes) noexcept {
  const std::size_t size = in_pages(bytes);
  const auto give = [](void* how_many, std::byte* memory) noexcept {
    alloc::pages::deallocate(memory, reinterpret_cast<std::uintptr_t>(how_many));
  };
  return new (alloc::pages::allocate(size))
      block{next,  give, reinterpret_cast<void*>(size),
            start, 0,    static_cast<std::uint32_t>(size - sizeof(block))};
}

void receive_buffer::give_back(block* b) noexcept { block::let_go(b, nullptr); }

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
  if (past < before->room)
    return before;
  const std::uint32_t beyond = (past - before->room) / each * each;
  return before->next = make(before->start + before->room + beyond, before->next);
}

// Copies `d`, which is not empty, to its place. Returns the buffer with the last byte.
receive_buffer::block* receive_buffer::write(seq at, std::span<const std::byte> d) noexcept {
  block* b = nearest(at);
  do {
    b = block_for(b, at);
    const auto offset = static_cast<std::uint32_t>(at - b->start);
    const auto n = std::min<std::uint32_t>(static_cast<std::uint32_t>(d.size()), b->room - offset);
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
  for (std::uint32_t done = 0; done < n;) {
    const std::span<const std::byte> piece = first();
    const auto here = std::min(n - done, static_cast<std::uint32_t>(piece.size()));
    std::memcpy(out.data() + done, piece.data(), here);
    done += here;
    skip(here);
  }
  return n;
}

// The first `bytes` of first() are done with, one at least.
void receive_buffer::skip(std::uint32_t bytes) noexcept {
  begin_ += bytes;
  size_ -= bytes;
  block* b = head_;
  if (begin_ == b->start + b->room) {
    head_ = b->next;
    give_back(b);
  }
  if (size_ != 0)
    return;
  // Nothing more in order: the buffer that was only partly filled goes too, unless it holds
  // the beginning of a range.
  tail_ = nullptr;
  b = head_;
  if (b == nullptr)
    return;
  for (const range& r : ranges())
    if (r.begin < b->start + b->room)
      return;
  head_ = b->next;
  give_back(b);
}

std::span<const std::byte> receive_buffer::first() const noexcept {
  if (size_ == 0)
    return {};
  const auto offset = static_cast<std::uint32_t>(begin_ - head_->start);
  return {head_->bytes() + offset, std::min(size_, head_->room - offset)};
}

void receive_buffer::consume(std::uint32_t bytes) noexcept {
  VTR_ASSERT(bytes <= first().size()); // more was consumed than data() shows
  if (bytes == 0)
    return;
#ifdef VTR_DEBUG_FILL // a reader who still looks at them reads nonsense, as from a pool
  std::memset(head_->bytes() + (begin_ - head_->start), 0xdd, bytes);
#endif
  skip(bytes);
}

lease receive_buffer::take(std::uint32_t bytes) noexcept {
  const std::span<const std::byte> piece = first();
  VTR_ASSERT(bytes != 0 && bytes <= piece.size()); // more was taken than data() shows
  ++head_->holders;
  lease given(head_->bytes() + (begin_ - head_->start), bytes, &block::let_go, head_);
  given.commit(bytes);
  skip(bytes);
  return given;
}

void receive_buffer::gather(std::uint32_t beyond) noexcept {
  const auto there = static_cast<std::uint32_t>(first().size());
  if (there == size_ || there > beyond)
    return;
  constexpr std::uint32_t ahead = 1024; // at least, for who asks for a byte more each time
  const std::uint32_t asked = std::min(beyond, size_);
  const std::uint32_t wanted = std::min(size_ - asked, std::max(asked, ahead)) + asked;
  block* into = head_;
  if (static_cast<std::uint32_t>(begin_ - into->start) + wanted > into->capacity) {
    const std::uint32_t room = wanted * 2;
    into = room <= stretch() ? make(begin_, head_) : make_large(begin_, head_, room);
    into->room = 0;
    head_ = into;
  }
  for (const seq until = begin_ + wanted; into->start + into->room != until;) {
    block* const from = into->next;
    const seq at = into->start + into->room;
    const auto offset = static_cast<std::uint32_t>(at - from->start);
    const auto n = std::min(static_cast<std::uint32_t>(until - at), from->room - offset);
    std::memcpy(into->bytes() + into->room, from->bytes() + offset, n);
    into->room += n;
    if (offset + n != from->room)
      continue;
    into->next = from->next; // all of its bytes lie in `into`
    if (tail_ == from)
      tail_ = into;
    give_back(from);
  }
}

void receive_buffer::settle() noexcept {
  // A range may lie in the same buffer, whose place is by its numbers. What lies in pages already
  // has room behind it, and goes on to larger ones only once it has filled them.
  if (size_ == 0 || range_count_ != 0 || tail_->capacity != stretch())
    return;
  const std::uint32_t bytes = size_;
  if (bytes >= stretch() / 2 || in_pages(2 * bytes) > pool_->buffer_size() / 2)
    return;
  block* const into = make_large(begin_, nullptr, 2 * bytes);
  into->room = into->capacity;
  (void)read({into->bytes(), bytes}); // all there is, so every buffer goes back
  begin_ = into->start;
  size_ = bytes;
  head_ = tail_ = into;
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
