// chunk_page_heap's out-of-line members (chunk_heap.hpp says what they do).
#pragma once

#include <vtr/allocators/chunk_heap.hpp>

namespace vtr::alloc {

template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::deallocate_order(void* run_start,
                                                                 unsigned order) noexcept {
  if (!run_start)
    return;
  VTR_ASSERT(order < orders);
  const std::size_t run = std::size_t{1} << order;
  if (order >= chunk_orders) {
    guard g(lock_);
    source_.give(run_start, run * page_bytes);
    return;
  }
  const auto addr = reinterpret_cast<word>(run_start);
  VTR_ASSERT(based_ && addr >= base_ && addr % (run * page_bytes) == 0);
  const word i = (addr - base_) / page_bytes;
  VTR_ASSERT(i % chunk_pages != 0); // not a header page
  // The count goes down before the run is visible on a stack: a give-back that finds every
  // page of the chunk then knows no deallocate is still about to write the header.
  const std::uint32_t before =
      header_of(i).held.fetch_sub(static_cast<std::uint32_t>(run), std::memory_order_acq_rel);
  VTR_ASSERT(before >= run);
  push(order, i);
  if (before == run) {
    guard g(lock_);
    give_back(chunk_of(i));
  }
}

template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void* chunk_page_heap<Sync, Source, ChunkBytes>::allocate_untracked(std::size_t bytes,
                                                                    std::size_t align) noexcept {
  VTR_ASSERT(valid_alignment(align));
  if (bytes == 0)
    bytes = 1;
  if (bytes > max_request || align > max_request)
    out_of_memory("page heap", bytes > align ? bytes : align);
  const std::size_t count = (bytes + page_bytes - 1) / page_bytes;
  const std::size_t align_pages = align <= page_bytes ? 1 : align / page_bytes;
  if (count > chunk_pages / 2 || align_pages > chunk_pages / 2)
    return take_direct(align_up(count * page_bytes, ChunkBytes),
                       align > ChunkBytes ? align : ChunkBytes);
  word i = fresh(count, align_pages);
  if (i == no_page)
    i = grow(orders, count, align_pages);
  if (i == no_page)
    out_of_memory("page heap", bytes);
  header_of(i).held.fetch_add(static_cast<std::uint32_t>(count), std::memory_order_relaxed);
  return page(i);
}

template <class Sync, chunk_source Source, std::size_t ChunkBytes>
auto chunk_page_heap<Sync, Source, ChunkBytes>::pop(unsigned o) noexcept -> word {
  word h = heads_[o].load(std::memory_order_acquire);
  for (;;) {
    const word top = h & index_mask; // index + 1
    if (top == 0)
      return no_page;
    // May be stale (another thread popped the run, or a give-back took the stack and gave
    // the chunk back); then the tag differs and the compare-and-swap fails.
    const word next = load_link(top - 1);
    const word desired = ((h & ~index_mask) + tag_one) | next;
    if (heads_[o].compare_exchange_weak(h, desired, std::memory_order_acquire,
                                        std::memory_order_acquire))
      return top - 1;
  }
}

// Pushes the chain first .. last, already linked, on order o's stack.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::push_chain(unsigned o, word first,
                                                           word last) noexcept {
  word h = heads_[o].load(std::memory_order_relaxed);
  for (;;) {
    store_link(last, h & index_mask);
    const word desired = ((h & ~index_mask) + tag_one) | (first + 1);
    if (heads_[o].compare_exchange_weak(h, desired, std::memory_order_release,
                                        std::memory_order_relaxed))
      return;
  }
}

// Empties order o's stack; returns its top (index + 1), 0 when it was empty. The tag moves
// on, so a pop that read the old head fails.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
auto chunk_page_heap<Sync, Source, ChunkBytes>::take_all(unsigned o) noexcept -> word {
  word h = heads_[o].load(std::memory_order_relaxed);
  for (;;) {
    if ((h & index_mask) == 0)
      return 0;
    if (heads_[o].compare_exchange_weak(h, (h & ~index_mask) + tag_one, std::memory_order_acquire,
                                        std::memory_order_relaxed))
      return h & index_mask;
  }
}

// `count` fresh pages from the current chunk, the first a multiple of `align_pages`
// (indexes are chunk aligned, so this is the address's alignment), or no_page when the
// chunk cannot hold them. The pages skipped go to the free stacks.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
auto chunk_page_heap<Sync, Source, ChunkBytes>::fresh(std::size_t count,
                                                      std::size_t align_pages) noexcept -> word {
  word cur = bump_.load(std::memory_order_acquire);
  for (;;) {
    if (cur == 0)
      return no_page;
    const word end = chunk_of(cur - 1) + chunk_pages;
    const word start = align_up(cur, align_pages);
    if (start > end || count > end - start)
      return no_page;
    if (bump_.compare_exchange_weak(cur, start + count, std::memory_order_acquire,
                                    std::memory_order_acquire)) {
      recycle(cur, start);
      return start;
    }
  }
}

// A run (o < chunk_orders) or untracked pages (o == orders) when the stack and the current
// chunk had none: under the lock, the stack and the chunk again (another thread may have
// pushed or installed meanwhile), then a new chunk. no_page: Source has none.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
auto chunk_page_heap<Sync, Source, ChunkBytes>::grow(unsigned o, std::size_t count,
                                                     std::size_t align_pages) noexcept -> word {
  guard g(lock_);
  if (o < chunk_orders) {
    const word i = pop(o);
    if (i != no_page)
      return i;
  }
  if (const word i = fresh(count, align_pages); i != no_page)
    return i;
  auto* chunk = static_cast<std::byte*>(source_.take(ChunkBytes, ChunkBytes));
  if (!chunk)
    return no_page;
  const auto addr = reinterpret_cast<word>(chunk);
  VTR_ASSERT(addr % ChunkBytes == 0);
  if (!based_) {
    base_ = addr > window_below ? addr - window_below : 0;
    based_ = true;
  }
  if (addr <= base_ || (addr - base_) / page_bytes > index_mask - 1 - chunk_pages) {
    source_.give(chunk, ChunkBytes);
    return no_page;
  }
  new (chunk) header; // `held` 0; the links are written only as runs are pushed
  const word first = (addr - base_) / page_bytes;
  const word start = align_up(first + 1, align_pages);
  recycle(first + 1, start);
  chunks_.fetch_add(1, std::memory_order_relaxed);
  // Release: the header and base_ are written before any thread carves from the chunk.
  const word old = bump_.exchange(start + count, std::memory_order_acq_rel);
  if (old != 0) {
    const word retired = chunk_of(old - 1);
    recycle(old, retired + chunk_pages);
    if (header_of(retired).held.load(std::memory_order_acquire) == 0)
      give_back(retired);
  }
  return start;
}

// Pages [i, end), which no one holds, cut into runs aligned to their sizes and pushed on
// their orders' stacks.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::recycle(word i, word end) noexcept {
  while (i < end) {
    auto k = static_cast<unsigned>(std::countr_zero(i)); // i > 0: index 0 is a header
    const auto fit = static_cast<unsigned>(std::bit_width(end - i) - 1); // 2^fit <= end - i
    if (k > fit)
      k = fit;
    if (k > chunk_orders - 1)
      k = chunk_orders - 1;
    push(k, i);
    i += word{1} << k;
  }
}

// Under the lock: gives `chunk` (its first index) back if every page of it is on the
// stacks and the spare is wholly free too, else makes it the spare when it is wholly free.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::give_back(word chunk) noexcept {
  word tops[chunk_orders];
  std::size_t found = 0, spare_found = 0;
  for (unsigned o = 0; o < chunk_orders; ++o) {
    tops[o] = take_all(o);
    for (word t = tops[o]; t != 0; t = load_link(t - 1)) {
      const word owner = chunk_of(t - 1);
      if (owner == chunk)
        found += std::size_t{1} << o;
      else if (owner == spare_)
        spare_found += std::size_t{1} << o;
    }
  }
  // The current chunk is never given back nor made the spare (its tail is not on the
  // stacks until it retires, and then grow() tries it again). A spare not wholly free any
  // more is replaced; a wholly free one stays, and the chunk goes back.
  const word current = chunk_of(bump_.load(std::memory_order_relaxed) - 1);
  bool give = false;
  if (found == data_pages && chunk != current) {
    if (spare_ != chunk && spare_found == data_pages)
      give = true;
    else
      spare_ = chunk;
  }
  // Every run goes back but the given chunk's, one chain per order.
  for (unsigned o = 0; o < chunk_orders; ++o) {
    word first = no_page, last = no_page;
    for (word t = tops[o]; t != 0;) {
      const word i = t - 1;
      t = load_link(i);
      if (give && chunk_of(i) == chunk)
        continue;
      if (first == no_page)
        first = i;
      else
        store_link(last, i + 1);
      last = i;
    }
    if (first != no_page)
      push_chain(o, first, last);
  }
  if (give) {
    source_.give(page(chunk), ChunkBytes);
    chunks_.fetch_sub(1, std::memory_order_relaxed);
    given_back_.fetch_add(1, std::memory_order_relaxed);
  }
}

template <class Sync, chunk_source Source, std::size_t ChunkBytes>
page_gauge chunk_page_heap<Sync, Source, ChunkBytes>::gauge() const noexcept {
  const std::size_t chunks = chunks_.load(std::memory_order_relaxed);
  const std::size_t taken = chunks * chunk_pages;
  std::size_t free = 0;
  for (unsigned o = 0; o < chunk_orders; ++o) {
    // A walk racing pops and pushes may read a stale link: the bound ends it.
    std::size_t runs = 0;
    for (word t = heads_[o].load(std::memory_order_acquire) & index_mask; t != 0 && runs < taken;
         t = load_link(t - 1), ++runs)
      free += std::size_t{1} << o;
  }
  if (const word cur = bump_.load(std::memory_order_acquire); cur != 0)
    free += chunk_of(cur - 1) + chunk_pages - cur; // the current chunk's pages past the bump
  const std::size_t unheld = free + chunks;        // the free pages and the header pages
  return {taken, taken > unheld ? taken - unheld : 0, free < taken ? free : taken};
}

template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void* chunk_page_heap<Sync, Source, ChunkBytes>::take_direct(std::size_t bytes,
                                                             std::size_t align) noexcept {
  void* run = nullptr;
  {
    guard g(lock_);
    run = source_.take(bytes, align);
  }
  if (!run)
    out_of_memory("page heap", bytes);
  return run;
}

} // namespace vtr::alloc
