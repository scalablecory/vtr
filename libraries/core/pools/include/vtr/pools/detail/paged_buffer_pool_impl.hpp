// paged_buffer_pool's out-of-line members (paged_buffer_pool.hpp says what they do).
#pragma once

#include <initializer_list>
#include <new>
#include <utility>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr {

template <alloc::allocator A>
constexpr paged_buffer_pool<A>::paged_buffer_pool(std::uint32_t buffer_size, A source) noexcept
    : buffer_pool(buffer_size, &grow, &release), source_(source),
      per_slab_(slab_count(buffer_size)) {
  // The largest slab's state bytes fit a record: at most a page of the smallest stride.
  static_assert(slab_count(1) <= alloc::page_bytes / alignment);
  static_assert(sizeof(slab) + alloc::page_bytes / alignment <= detail::slab_record_bytes);
}

template <alloc::allocator A>
paged_buffer_pool<A>::~paged_buffer_pool() {
  VTR_ASSERT(stats_.live_bytes == 0);
  free_ = nullptr;
  if (current_ != nullptr)
    give_slab(current_);
  while (partial_ != nullptr)
    give_slab(partial_);
}

template <alloc::allocator A>
bool paged_buffer_pool<A>::owns(const std::byte* address) const noexcept {
  const auto at = reinterpret_cast<std::uintptr_t>(address);
  const auto in = [&](const slab* s) {
    const auto first = reinterpret_cast<std::uintptr_t>(s->first);
    return at >= first && at - first < std::size_t{stride_} * s->count;
  };
  if (current_ != nullptr && in(current_))
    return true;
  for (const slab* list : {partial_, full_})
    for (const slab* s = list; s != nullptr; s = s->next)
      if (in(s))
        return true;
  return false;
}

template <alloc::allocator A>
bool paged_buffer_pool<A>::grow(buffer_pool& base) noexcept {
  auto& self = static_cast<paged_buffer_pool&>(base);
  if (slab* full = self.current_; full != nullptr) { // the base list is empty: all leased
    full->free = nullptr;
    full->unused = 0;
    link(self.full_, full);
    self.current_ = nullptr;
  }
  slab* s = self.partial_;
  if (s != nullptr) {
    unlink(s);
    if (s == self.spare_)
      self.spare_ = nullptr;
  } else {
    s = self.take_slab();
    if (s == nullptr)
      return false;
  }
  self.current_ = s;
  self.guest_ = false;
  self.free_ = s->free;
  s->free = nullptr;
  return true;
}

template <alloc::allocator A>
void paged_buffer_pool<A>::release(void* ctx, std::byte* storage) noexcept {
  auto* home = static_cast<slab*>(ctx);
  paged_buffer_pool& self = *home->pool;
  const auto at = reinterpret_cast<std::uintptr_t>(storage);
  const auto first = reinterpret_cast<std::uintptr_t>(home->first);
  const std::size_t off = at - first; // below the first buffer: wraps past every buffer
  // Within the slab's buffers, the offset fits 32 bits: one 32-bit division.
  if (off >= std::size_t{self.stride_} * home->count ||
      static_cast<std::uint32_t>(off) % self.stride_ != 0)
    vtr::panic("paged_buffer_pool: release of a pointer that is not one of its buffers");
  const std::uint32_t index = static_cast<std::uint32_t>(off) / self.stride_;
  std::uint8_t* state = home->state() + index;
  if (*state != leased_state)
    vtr::panic("paged_buffer_pool: release of a buffer that is not leased");
  *state = free_state;
  self.stats_.live_bytes -= self.size_;
  self.stats_.cached_bytes += self.size_;
  fill_returned(storage, self.size_);
  if (self.guest_ && self.free_ != nullptr) { // not taken again: it goes home
    node* guest = std::exchange(self.free_, nullptr);
    self.join(static_cast<slab*>(guest->ctx), reinterpret_cast<std::byte*>(guest), guest->state);
  }
  // Beside the current slab's buffers there is no place for a guest, and the last buffer to
  // come back is none, so an idle pool holds no slab for one.
  self.guest_ = self.free_ == nullptr && home != self.current_ && self.stats_.live_bytes != 0;
  if (self.guest_ || home == self.current_)
    self.push(storage, state, home);
  else
    self.join(home, storage, state);
  if (home != self.current_)
    return;
  if (slab* spare = self.spare_;
      spare != nullptr && self.stats_.cached_bytes >= 2 * self.slab_worth()) {
    self.spare_ = nullptr;
    self.give_slab(spare);
  }
}

// Puts a free buffer on the list of its slab, which is not current, and gives the slab back
// when that was the last one missing and the other free buffers fill a slab.
template <alloc::allocator A>
void paged_buffer_pool<A>::join(slab* home, std::byte* storage, std::uint8_t* state) noexcept {
  put(home, storage, state);
  if (++home->unused == 1) {
    unlink(home);
    link(partial_, home);
  }
  if (home->unused != home->count)
    return;
  if (stats_.cached_bytes >= 2 * slab_worth())
    give_slab(home);
  else
    spare_ = home;
}

// Puts `storage`, whose state byte is `state`, on its slab's own free list.
template <alloc::allocator A>
void paged_buffer_pool<A>::put(slab* home, std::byte* storage, std::uint8_t* state) noexcept {
  auto* n = reinterpret_cast<node*>(storage);
  n->next = home->free;
  n->state = state;
  n->ctx = home;
  home->free = n;
}

// A new slab with every buffer free on its own list, or null when default_pool refuses its
// record or A its run.
template <alloc::allocator A>
auto paged_buffer_pool<A>::take_slab() noexcept -> slab* {
  void* record = detail::take_slab_record();
  void* run = record != nullptr ? source_.allocate(run_bytes(), alignment) : nullptr;
  if (run == nullptr) {
    detail::give_slab_record(record); // nothing for null
    ++slabs_.refusals;
    return nullptr;
  }
  auto* fresh = ::new (record) slab;
  fresh->first = static_cast<std::byte*>(run);
  fresh->pool = this;
  fresh->pprev = nullptr;
  fresh->next = nullptr;
  fresh->count = fresh->unused = per_slab_;
  fresh->free = nullptr;
  // The lowest buffer first. Not unrolled: it runs once a slab, and a copy is bytes in every
  // image.
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
  for (std::uint32_t i = per_slab_; i-- > 0;) {
    fresh->state()[i] = free_state;
    put(fresh, fresh->first + std::size_t{stride_} * i, fresh->state() + i);
  }
  count_ += per_slab_;
  stats_.reserved_bytes += std::size_t{size_} * per_slab_;
  stats_.cached_bytes += std::size_t{size_} * per_slab_;
  ++slabs_.slabs;
  ++slabs_.taken;
  return fresh;
}

// Gives back `s`, every buffer free, taking it off its list first (partial_; none while
// current).
template <alloc::allocator A>
void paged_buffer_pool<A>::give_slab(slab* s) noexcept {
  if (s->pprev != nullptr)
    unlink(s);
  count_ -= s->count;
  stats_.reserved_bytes -= std::size_t{size_} * s->count;
  stats_.cached_bytes -= std::size_t{size_} * s->count;
  --slabs_.slabs;
  ++slabs_.given_back;
  source_.deallocate(s->first, run_bytes(), alignment);
  s->~slab();
  detail::give_slab_record(s);
}

template <alloc::allocator A>
void paged_buffer_pool<A>::link(slab*& head, slab* item) noexcept {
  item->pprev = &head;
  item->next = head;
  if (head != nullptr)
    head->pprev = &item->next;
  head = item;
}

// No head to name: the link that points at `item` (a list head or the previous slab's
// next) is in its pprev.
template <alloc::allocator A>
void paged_buffer_pool<A>::unlink(slab* item) noexcept {
  *item->pprev = item->next;
  if (item->next != nullptr)
    item->next->pprev = item->pprev;
  item->pprev = nullptr;
  item->next = nullptr;
}

} // namespace vtr
