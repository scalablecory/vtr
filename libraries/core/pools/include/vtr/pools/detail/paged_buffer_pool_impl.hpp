// paged_buffer_pool's out-of-line members (paged_buffer_pool.hpp says what they do).
#pragma once

#include <initializer_list>
#include <new>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr {

template <alloc::allocator A>
paged_buffer_pool<A>::paged_buffer_pool(std::uint32_t buffer_size, A source) noexcept
    : buffer_pool(buffer_size, &grow, &release), source_(source),
      per_slab_(stride_ > large_stride ? 1 : small_count(stride_)) {}

template <alloc::allocator A>
paged_buffer_pool<A>::~paged_buffer_pool() {
  VTR_ASSERT(stats_.live_bytes == 0);
  free_ = nullptr;
  if (current_ != nullptr)
    give_slab(current_);
  while (partial_ != nullptr) {
    slab* s = partial_;
    unlink(partial_, s);
    give_slab(s);
  }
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

// The most buffers of `stride` bytes that fit a slab_bytes run after the header and their
// state bytes (the buffers start on the alignment). The first estimate (each buffer costs
// its stride and a state byte) fits for every stride a slab takes, as the static_assert
// checks; it is at most one short (a stride of 320: 203 of 204).
template <alloc::allocator A>
std::uint32_t paged_buffer_pool<A>::small_count(std::size_t stride) noexcept {
  constexpr auto fits = [](std::size_t each, std::size_t n) {
    return round(sizeof(slab) + n) + n * each <= slab_bytes;
  };
  constexpr auto estimate = [](std::size_t each) {
    return (slab_bytes - round(sizeof(slab))) / (each + 1);
  };
  static_assert([fits, estimate] {
    for (std::size_t each = alignment; each <= large_stride; each += alignment)
      if (!fits(each, estimate(each)))
        return false;
    return true;
  }());
  std::size_t n = estimate(stride);
  while (fits(stride, n + 1))
    ++n;
  return static_cast<std::uint32_t>(n);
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
    unlink(self.partial_, s);
    if (s == self.spare_)
      self.spare_ = nullptr;
  } else {
    s = self.take_slab();
    if (s == nullptr)
      return false;
  }
  self.current_ = s;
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
  if (off % self.stride_ != 0 || off / self.stride_ >= home->count)
    vtr::panic("paged_buffer_pool: release of a pointer that is not one of its buffers");
  std::uint8_t* state = home->state() + off / self.stride_;
  if (*state != leased_state)
    vtr::panic("paged_buffer_pool: release of a buffer that is not leased");
  *state = free_state;
  self.stats_.live_bytes -= self.size_;
  self.stats_.cached_bytes += self.size_;
  const std::size_t slab_worth = std::size_t{self.size_} * self.per_slab_;
  if (home == self.current_) {
    self.push(storage, state, home);
    if (slab* spare = self.spare_; spare != nullptr && self.stats_.cached_bytes >= 2 * slab_worth) {
      self.spare_ = nullptr;
      unlink(self.partial_, spare);
      self.give_slab(spare);
    }
    return;
  }
  put(home, storage, state);
  if (++home->unused == 1) {
    unlink(self.full_, home);
    link(self.partial_, home);
  }
  if (home->unused != home->count)
    return;
  if (self.stats_.cached_bytes >= 2 * slab_worth) { // the others fill a slab: give it back
    unlink(self.partial_, home);
    self.give_slab(home);
  } else {
    self.spare_ = home;
  }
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

// A new slab with every buffer free on its own list, or null when A refuses.
template <alloc::allocator A>
auto paged_buffer_pool<A>::take_slab() noexcept -> slab* {
  slab* fresh = nullptr;
  if (large()) {
    fresh = take_record();
    void* run = fresh != nullptr ? source_.allocate(stride_, alignment) : nullptr;
    if (run == nullptr) {
      if (fresh != nullptr)
        give_record(fresh);
      ++slabs_.refusals;
      return nullptr;
    }
    fresh->first = static_cast<std::byte*>(run);
  } else {
    void* run = source_.allocate(slab_bytes, alignment);
    if (run == nullptr) {
      ++slabs_.refusals;
      return nullptr;
    }
    fresh = ::new (run) slab{};
    fresh->first = static_cast<std::byte*>(run) + round(sizeof(slab) + per_slab_);
  }
  fresh->pool = this;
  fresh->prev = fresh->next = nullptr;
  fresh->count = fresh->unused = per_slab_;
  fresh->free = nullptr;
  for (std::uint32_t i = per_slab_; i-- > 0;) { // the lowest buffer first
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

// Gives back `s`, every buffer free and on no list.
template <alloc::allocator A>
void paged_buffer_pool<A>::give_slab(slab* s) noexcept {
  count_ -= s->count;
  stats_.reserved_bytes -= std::size_t{size_} * s->count;
  stats_.cached_bytes -= std::size_t{size_} * s->count;
  --slabs_.slabs;
  ++slabs_.given_back;
  if (large()) {
    source_.deallocate(s->first, stride_, alignment);
    give_record(s);
  } else {
    s->~slab();
    source_.deallocate(s, slab_bytes, alignment);
  }
}

// A record for a large buffer's header, or null when A refuses a record page.
template <alloc::allocator A>
auto paged_buffer_pool<A>::take_record() noexcept -> slab* {
  record_page* page = open_records_;
  if (page == nullptr) {
    void* run = source_.allocate(record_page_bytes, record_page_bytes);
    if (run == nullptr)
      return nullptr;
    page = ::new (run) record_page{};
    for (std::size_t k = records_per_page; k-- > 0;) {
      auto* r = ::new (static_cast<std::byte*>(run) + records_offset + k * record_bytes) slab{};
      r->next = page->free;
      page->free = r;
    }
    link(open_records_, page);
  }
  slab* r = page->free;
  page->free = r->next;
  ++page->used;
  if (page->free == nullptr)
    unlink(open_records_, page);
  return r;
}

template <alloc::allocator A>
void paged_buffer_pool<A>::give_record(slab* r) noexcept {
  auto* page = reinterpret_cast<record_page*>(reinterpret_cast<std::uintptr_t>(r) &
                                              ~std::uintptr_t{record_page_bytes - 1});
  const bool was_full = page->free == nullptr;
  r->next = page->free;
  page->free = r;
  if (--page->used == 0) {
    if (!was_full)
      unlink(open_records_, page);
    page->~record_page();
    source_.deallocate(page, record_page_bytes, record_page_bytes);
    return;
  }
  if (was_full)
    link(open_records_, page);
}

template <alloc::allocator A>
template <class T>
void paged_buffer_pool<A>::link(T*& head, T* item) noexcept {
  item->prev = nullptr;
  item->next = head;
  if (head != nullptr)
    head->prev = item;
  head = item;
}

template <alloc::allocator A>
template <class T>
void paged_buffer_pool<A>::unlink(T*& head, T* item) noexcept {
  if (item->prev != nullptr)
    item->prev->next = item->next;
  else
    head = item->next;
  if (item->next != nullptr)
    item->next->prev = item->prev;
  item->prev = item->next = nullptr;
}

} // namespace vtr
