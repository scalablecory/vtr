// heap's members (heap.hpp, included at its end).
#pragma once

#include <bit>
#include <vtr/gheap/heap.hpp>

namespace vtr::gheap {

// ---- lists

template <class Store>
void heap<Store>::run_list::append(slot& run) noexcept {
  run.next = nullptr;
  run.previous = last;
  (last != nullptr ? last->next : first) = &run;
  last = &run;
}

template <class Store>
void heap<Store>::run_list::remove(slot& run) noexcept {
  (run.previous != nullptr ? run.previous->next : first) = run.next;
  (run.next != nullptr ? run.next->previous : last) = run.previous;
}

template <class Store>
void heap<Store>::file(segment_type& one) noexcept {
  one.longest = static_cast<std::uint32_t>(one.longest_free());
  segment_type*& head = filed_[one.longest];
  one.previous = nullptr;
  one.next = head;
  if (head != nullptr)
    head->previous = &one;
  head = &one;
  rooms_ |= std::uint32_t{1} << one.longest;
}

template <class Store>
void heap<Store>::unfile(segment_type& one) noexcept {
  if (one.next != nullptr)
    one.next->previous = one.previous;
  if (one.previous != nullptr) {
    one.previous->next = one.next;
    return;
  }
  filed_[one.longest] = one.next;
  if (one.next == nullptr)
    rooms_ &= ~(std::uint32_t{1} << one.longest);
}

// ---- segments and runs

// The segment whose longest free run is the shortest that still holds `pages`: the fullest
// ones fill, and the others get to empty.
template <class Store>
auto heap<Store>::with_room(std::size_t pages) const noexcept -> segment_type* {
  const std::uint32_t enough = rooms_ & ~((std::uint32_t{1} << pages) - 1);
  return enough == 0 ? nullptr : filed_[std::countr_zero(enough)];
}

template <class Store>
auto heap<Store>::add_segment() noexcept -> segment_type* {
  std::byte* const memory = store_->take_segment();
  if (memory == nullptr)
    return nullptr;
  auto* const added = ::new (static_cast<void*>(memory)) segment_type(heap_id<sync>::of(this));
  if (ring_ == nullptr) {
    added->ring_next = added->ring_previous = added;
    ring_ = added;
    if constexpr (returns)
      bound_.next = added;
  } else { // just before ring_: the last the sweep comes to
    added->ring_next = ring_;
    added->ring_previous = ring_->ring_previous;
    ring_->ring_previous->ring_next = added;
    ring_->ring_previous = added;
  }
  ++segments_;
  file(*added);
  return added;
}

template <class Store>
void heap<Store>::remove_segment(segment_type& one) noexcept {
  if (--segments_ == 0) {
    ring_ = nullptr;
    if constexpr (returns)
      bound_.next = nullptr;
  } else {
    one.ring_previous->ring_next = one.ring_next;
    one.ring_next->ring_previous = one.ring_previous;
    if (ring_ == &one)
      ring_ = one.ring_next;
    if constexpr (returns)
      if (bound_.next == &one)
        bound_.next = one.ring_next;
  }
  if constexpr (returns)
    reuse(one, one.returned);
  store_->give_segment(reinterpret_cast<std::byte*>(&one));
}

template <class Store>
void heap<Store>::reuse(segment_type& one, std::uint32_t pages) noexcept {
  const std::uint32_t back = one.returned & pages;
  if (back == 0)
    return;
  const auto count = static_cast<std::uint32_t>(std::popcount(back));
  one.returned &= ~pages;
  bound_.returned -= count;
  store_->reuse_pages(std::size_t{count} * policy::shape.page_bytes);
}

template <class Store>
auto heap<Store>::take_run(std::size_t cls) noexcept -> slot* {
  const std::size_t pages = classes::run_pages(cls);
  segment_type* from = with_room(pages);
  if (from == nullptr) {
    // Before the heap grows: what other heaps freed may leave room.
    if (ring_ != nullptr && sweep(false))
      from = with_room(pages);
    if (from == nullptr)
      from = add_segment();
    if (from == nullptr)
      return nullptr;
  }
  unfile(*from);
  const std::size_t first = from->find_free(pages);
  const std::uint32_t taken = segment_type::mask_of(first, pages);
  from->free_pages &= ~taken;
  if constexpr (returns) {
    bound_.used += static_cast<std::uint32_t>(pages);
    if ((from->returned & taken) != 0) {
      // Wanted again before purge_delay_ms has passed: better kept.
      if (store_->delays_since(bound_.since) == 0)
        bound_.missed += static_cast<std::uint32_t>(std::popcount(from->returned & taken));
      reuse(*from, taken);
    }
  }
  file(*from);
  for (std::size_t i = first; i < first + pages; ++i)
    from->first_page[i] = static_cast<std::uint8_t>(first);
  return ::new (static_cast<void*>(&from->slots[first]))
      slot{.page = {static_cast<std::uint32_t>(classes::block_bytes(cls)),
                    classes::run_capacity(cls), keys_.next(store_->keys())},
           .size_class = static_cast<std::uint8_t>(cls),
           .run = static_cast<std::uint8_t>(pages)};
}

template <class Store>
bool heap<Store>::retire(slot& run) noexcept {
  segment_type& in = *segment_type::of(&run);
  bins_[run.size_class].available.remove(run);
  const auto first = static_cast<std::size_t>(&run - in.slots);
  unfile(in);
  in.free_pages |= segment_type::mask_of(first, run.run);
  for (std::size_t i = first; i < first + run.run; ++i)
    in.first_page[i] = 0;
  if constexpr (returns)
    bound_.used -= run.run;
  if (in.free_pages == segment_type::every_page) {
    remove_segment(in);
    return true;
  }
  file(in);
  return false;
}

template <class Store>
void heap<Store>::make_available(slot& run) noexcept {
  bin& of_class = bins_[run.size_class];
  if constexpr (concurrent)
    of_class.full.remove(run);
  run.full = false;
  of_class.available.append(run);
}

// ---- allocation

template <class Store>
void* heap<Store>::allocate_slow(std::size_t cls) noexcept {
  flush();
  bin& of_class = bins_[cls];
  while (slot* const run = of_class.available.first) {
    if (void* const block = run->page.allocate(segment_type::of(run)->blocks_of(*run)))
      return block;
    of_class.available.remove(*run);
    run->full = true;
    if constexpr (concurrent)
      of_class.full.append(*run);
  }
  if constexpr (concurrent)
    // Each full page looked at in vain goes to the end, so however many there are, all are
    // looked at again before their number has grown by more than about an eighth.
    for (std::size_t looked = 0; looked < full_scan; ++looked) {
      slot* const run = of_class.full.first;
      if (run == nullptr)
        break;
      if (run->page.take_remote()) {
        make_available(*run);
        return run->page.allocate(segment_type::of(run)->blocks_of(*run));
      }
      of_class.full.remove(*run);
      of_class.full.append(*run);
    }
  slot* const run = take_run(cls);
  if (run == nullptr)
    return nullptr;
  of_class.available.append(*run);
  store_->purge(1);
  return run->page.allocate(segment_type::of(run)->blocks_of(*run));
}

template <class Store>
void* heap<Store>::reallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
  if (block == nullptr)
    return allocate(bytes, align);
  if (!alloc::valid_alignment(align))
    return nullptr;
  std::size_t have = 0;
  // In place only when a sized free with the new size would still find the block's class.
  if (segment_type::of(block) == block) {
    have = store_->large_bytes(block);
    if (!classes::serves(bytes, align) && bytes <= have && bytes >= have / 2 &&
        reinterpret_cast<std::uintptr_t>(block) % alloc::resolve_alignment(bytes, align) == 0)
      return block;
  } else {
    const slot& run = run_given(*store_, block, heap_id<sync>::of(this));
    have = run.page.block_bytes();
    if (classes::serves(bytes, align) && classes::class_of(bytes, align) == run.size_class)
      return block;
  }
  void* const moved = allocate(bytes, align);
  if (moved == nullptr)
    return nullptr;
  __builtin_memcpy(moved, block, bytes < have ? bytes : have);
  deallocate(block);
  return moved;
}

// ---- free

template <class Store>
template <bool Known>
VTR_ALLOC_FORCE_INLINE inline auto heap<Store>::place_of(const Store& store,
                                                         const void* block) noexcept
    -> block_place {
  segment_type* const in = segment_type::of(block);
  if constexpr (hardening::checks && !Known)
    if (!store.owns_segment(in)) [[unlikely]]
      vtr::panic("gheap: not a block of this heap");
  const std::size_t first = in->first_page[in->page_index(block)];
  slot& run = in->slots[first];
  if constexpr (hardening::checks) {
    if (first == 0) [[unlikely]]
      vtr::panic("gheap: not a block of this heap, or freed twice");
    const auto offset =
        static_cast<std::size_t>(static_cast<const std::byte*>(block) - in->page_address(first));
    if (!classes::starts_block(run.size_class, offset)) [[unlikely]]
      vtr::panic("gheap: not the start of a block");
    return {run, offset};
  }
  return {run, 0};
}

template <class Store>
template <bool Known, class Class>
VTR_ALLOC_FORCE_INLINE inline auto heap<Store>::run_given(const Store& store, const void* block,
                                                          heap_id<sync> self, Class cls) noexcept
    -> slot& {
  constexpr bool has_class = hardening::checks && !std::is_same_v<Class, any_class>;
  constexpr const char* other_size = "gheap: freed with another size than allocated";
  if constexpr (has_class && !Known)
    if (segment_type::of(block) == block) [[unlikely]] // a large one
      vtr::panic(other_size);
  const auto [run, offset] = place_of<Known>(store, block);
  if constexpr (hardening::checks) {
    const segment_type* const in = segment_type::of(block);
    // Chance alone makes a block of the caller's look free once in 2^32 on a 32-bit target;
    // that its link also leads to a block of the same segment, or nowhere, it does not.
    const void* next = nullptr;
    if (run.page.looks_free(block, next) && (next == nullptr || segment_type::of(next) == in))
        [[unlikely]]
      vtr::panic("gheap: double free");
    if (in->owner == self) {
      if (!run.page.ever_used(offset)) [[unlikely]]
        vtr::panic("gheap: a block never handed out");
    } else if (!run.page.holds(offset)) [[unlikely]] {
      vtr::panic("gheap: not the start of a block");
    }
  }
  if constexpr (has_class)
    if (run.size_class != cls) [[unlikely]]
      vtr::panic(other_size);
  return run;
}

template <class Store>
void heap<Store>::deallocate_unowned(Store& store, void* block) noexcept
  requires sync::is_concurrent
{
  if (segment_type::of(block) == block)
    return store.deallocate_large(block);
  run_given(store, block, {}).page.deallocate_remote(block);
}
template <class Store>
void heap<Store>::deallocate_unowned(Store& store, void* block, std::size_t bytes,
                                     std::size_t align) noexcept
  requires sync::is_concurrent
{
  if (!classes::serves(bytes, align))
    return store.deallocate_large(block);
  run_given(store, block, {}, classes::class_of(bytes, align)).page.deallocate_remote(block);
}

template <class Store>
template <class Class>
VTR_ALLOC_FORCE_INLINE inline void heap<Store>::free_small(void* block, Class cls) noexcept {
  if constexpr (hardening::checks)
    if (!store_->owns_segment_at_once(segment_type::of(block))) [[unlikely]]
      return free_searched(block, cls);
  free_into(run_given<true>(*store_, block, heap_id<sync>::of(this), cls), block);
}
template <class Store>
template <class Class>
void heap<Store>::free_searched(void* block, Class cls) noexcept {
  free_into(run_given(*store_, block, heap_id<sync>::of(this), cls), block);
}

template <class Store>
VTR_ALLOC_FORCE_INLINE inline void heap<Store>::free_into(slot& run, void* block) noexcept {
  if constexpr (concurrent)
    if (segment_type::of(block)->owner != heap_id<sync>::of(this)) [[unlikely]]
      return free_remote(run, block);
  run.page.deallocate(block);
  if (run.full || run.page.used() == 0) [[unlikely]]
    after_free(run);
}

template <class Store>
void heap<Store>::after_free(slot& run) noexcept {
  if (run.full)
    make_available(run);
  if (run.page.used() != 0)
    return;
  run.idle = false;
  if (run.previous == nullptr && run.next == nullptr)
    return;
  [[maybe_unused]] const bool segment_gone = retire(run);
  if constexpr (returns)
    if (!segment_gone)
      trim();
}

template <class Store>
void heap<Store>::free_remote(slot& run, void* block) noexcept {
  if constexpr (concurrent) {
    if (chain_.page != &run)
      flush();
    chain_.first = run.page.link_remote(block, chain_.first);
    if (chain_.blocks++ == 0) {
      chain_.page = &run;
      chain_.last = chain_.first;
    }
    if (chain_.blocks == chain_blocks ||
        chain_.blocks * run.page.block_bytes() >= policy::shape.page_bytes)
      flush();
  }
}

template <class Store>
void heap<Store>::flush() noexcept {
  if constexpr (concurrent)
    if (chain_.page != nullptr) {
      chain_.page->page.push_remote(chain_.first, chain_.last);
      chain_ = {};
    }
}

// ---- giving back

template <class Store>
bool heap<Store>::sweep_run(slot& run, bool keep_none, bool& segment_gone) noexcept {
  const bool taken = run.page.take_remote();
  if (taken && run.full)
    make_available(run);
  if (run.page.used() != 0)
    return taken;
  const bool only = run.previous == nullptr && run.next == nullptr;
  if (only && !keep_none && !run.idle) {
    run.idle = true; // a free after this one says otherwise
    kept_ = true;
    return taken;
  }
  segment_gone = retire(run);
  return true;
}

template <class Store>
bool heap<Store>::sweep(bool keep_none, [[maybe_unused]] bool return_pages) noexcept {
  segment_type& one = *ring_;
  ring_ = one.ring_next;
  bool found = false, gone = false;
  for (std::size_t page = 1; page < segment_type::pages;) {
    if (one.first_page[page] == 0) {
      ++page;
      continue;
    }
    slot& run = one.slots[page];
    page += run.run;
    found = sweep_run(run, keep_none, gone) || found;
    if (gone)
      return true;
  }
  if constexpr (returns) {
    if (return_pages || store_->over_target())
      return_free_pages(one);
    else
      found = trim() || found;
  }
  return found;
}

template <class Store>
bool heap<Store>::trim() noexcept {
  const std::size_t kept = free_kept();
  const std::size_t plain = plain_bound();
  if (kept <= plain || bound_.refused) [[likely]]
    return false;
  if (bound_.missed != 0) {
    // Once for each delay, so that what a busy time taught is forgotten after it.
    if (const std::uint64_t delays = store_->delays_since(bound_.since); delays != 0) {
      bound_.missed = delays < 32 ? bound_.missed >> delays : 0;
      bound_.since = store_->now();
    }
  }
  if (kept <= plain + bound_.missed)
    return false;
  // Segments with less than the average wait, so that the system is called for many pages at a
  // time: one with the average there always is. Going on until well below the bound, to be
  // called less often, takes more calls: the pages are wanted again.
  for (std::size_t looked = 0; looked < trim_looks; ++looked) {
    segment_type& one = *bound_.next;
    bound_.next = one.ring_next;
    const auto pages = static_cast<std::size_t>(std::popcount(one.free_pages & ~one.returned));
    if (pages * segments_ >= kept) {
      if (bound_.missed == 0)
        bound_.since = store_->now();
      return_free_pages(one);
      return !bound_.refused;
    }
  }
  return false;
}

template <class Store>
void heap<Store>::return_free_pages(segment_type& one) noexcept {
  for (std::uint32_t left = one.free_pages & ~one.returned; left != 0;) {
    const auto first = static_cast<std::size_t>(std::countr_zero(left));
    const auto run = static_cast<std::size_t>(std::countr_one(left >> first));
    const std::uint32_t mask = segment_type::mask_of(first, run);
    left &= ~mask;
    if (!store_->return_pages({one.page_address(first), run * policy::shape.page_bytes})) {
      bound_.refused = true; // the provider keeps them: so it will the rest
      return;
    }
    one.returned |= mask;
    bound_.returned += static_cast<std::uint32_t>(run);
  }
}

template <class Store>
more heap<Store>::look(std::size_t segments) noexcept {
  flush();
  for (std::size_t left = segments < segments_ ? segments : segments_; left > 0 && ring_ != nullptr;
       --left)
    if (sweep(false))
      end_round();
    else
      ++quiet_;
  const more cached = store_->purge(segments);
  if (quiet_ < segments_)
    return more::now;
  return cached == more::none && (kept_ || bound_falls()) ? more::later : cached;
}

template <class Store>
more heap<Store>::collect(std::size_t segments) noexcept {
  const more left = look(segments);
  if (left != more::now)
    end_round();
  return left;
}

template <class Store>
void heap<Store>::collect_all() noexcept {
  flush();
  for (std::size_t left = segments_; left > 0; --left)
    sweep(true);
}

template <class Store>
void heap<Store>::give_back() noexcept {
  flush();
  for (std::size_t left = segments_; left > 0; --left)
    sweep(true, true);
  if constexpr (returns)
    bound_.missed = 0; // the program says that it will not need them soon
  store_->purge_all();
}

template <class Store>
heap<Store>::~heap() {
  collect_all();
  if (segments_ != 0)
    vtr::panic("gheap: a heap destroyed with blocks out");
}

// ---- inspection

template <class Store>
std::size_t heap<Store>::usable_size(const Store& store, const void* block) noexcept {
  if (segment_type::of(block) == block)
    return store.large_bytes(block);
  const auto [run, offset] = place_of(store, block);
  if constexpr (hardening::checks)
    if (!run.page.holds(offset)) [[unlikely]]
      vtr::panic("gheap: not the start of a block");
  return run.page.block_bytes();
}

template <class Store>
heap_stats heap<Store>::stats() const noexcept {
  heap_stats now{.segments = segments_};
  const segment_type* one = ring_;
  for (std::size_t left = segments_; left > 0; --left, one = one->ring_next)
    for (std::size_t page = 1; page < segment_type::pages; ++page) {
      if (one->first_page[page] != page)
        continue;
      const slot& run = one->slots[page];
      now.pages += run.run;
      now.blocks += run.page.used();
      now.block_bytes += std::size_t{run.page.used()} * run.page.block_bytes();
    }
  return now;
}

template <class Store>
const char* heap<Store>::inconsistency() const noexcept {
  std::size_t runs = 0, listed = 0;
  [[maybe_unused]] std::size_t used = 0, returned = 0;
  [[maybe_unused]] bool next_is_ours = ring_ == nullptr;
  segment_type* one = ring_;
  for (std::size_t left = segments_; left > 0; --left, one = one->ring_next) {
    if constexpr (returns) {
      next_is_ours = next_is_ours || one == bound_.next;
      used += segment_type::pages - 1 - static_cast<std::size_t>(std::popcount(one->free_pages));
      returned += static_cast<std::size_t>(std::popcount(one->returned));
    }
    if (one->longest != one->longest_free() || (rooms_ >> one->longest & 1) == 0)
      return "a segment is filed under another length";
    if ((one->returned & ~one->free_pages) != 0)
      return "a page in use counts as returned";
    std::uint32_t taken = 0;
    for (std::size_t page = 1; page < segment_type::pages; ++page) {
      if (one->first_page[page] == 0)
        continue;
      taken |= std::uint32_t{1} << page;
      if (one->first_page[page] != page)
        continue;
      ++runs;
      const slot& run = one->slots[page];
      if (!run.page.consistent(one->blocks_of(run)))
        return "a page's lists do not add up";
      if (run.full && run.page.used() != run.page.capacity())
        return "a page counted full is not";
      if constexpr (!concurrent)
        listed += run.full ? 1 : 0; // on no list
    }
    if ((taken | one->free_pages) != segment_type::every_page || (taken & one->free_pages) != 0)
      return "a segment's pages do not add up";
  }
  if (one != ring_)
    return "the ring does not hold every segment";
  if constexpr (returns) {
    if (used != bound_.used || returned != bound_.returned)
      return "the heap's counts of pages do not add up";
    if (!next_is_ours)
      return "the next segment to trim is not the heap's";
  }
  for (const bin& of_class : bins_) {
    for (const slot* run = of_class.available.first; run != nullptr; run = run->next, ++listed)
      if (run->full || listed > runs)
        return "a full page is listed as available";
    if constexpr (concurrent)
      for (const slot* run = of_class.full.first; run != nullptr; run = run->next, ++listed)
        if (!run->full || listed > runs)
          return "an available page is listed as full";
  }
  return listed == runs ? nullptr : "a page is on no list";
}

} // namespace vtr::gheap
