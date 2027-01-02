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
  const bool last = before == run;
  if (last) // one push for both, and no guard: nothing here throws
    lock_.lock();
  push(order, i);
  bool waves = false; // the order's runs are used again and again: no chunk goes back for them
  if constexpr (cooling_source<Source>)
    waves = cools(order) && warm_.more[order].load(std::memory_order_relaxed) != 0;
  if (last) {
    if (!waves)
      give_back(chunk_of(i));
    lock_.unlock();
  }
  if constexpr (cooling_source<Source>) {
    if (cools(order)) {
      const int had = warm_.of[order].fetch_add(1, std::memory_order_relaxed);
      if (waves || had >= static_cast<int>(warm_runs(order)))
        look_at_waves(order, had + 1);
    }
  }
}

// `runs` of the order without memory are taken: those of them that had lost it may stay warm.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::taken_again(unsigned order, int runs) noexcept
  requires cooling_source<Source>
{
  const int lost = warm_.lost[order].load(std::memory_order_relaxed);
  if (runs > lost)
    runs = lost;
  if (runs <= 0)
    return;
  warm_.lost[order].fetch_sub(runs, std::memory_order_relaxed);
  const int most = static_cast<int>(most_waves / (page_bytes << order));
  const int more = warm_.more[order].load(std::memory_order_relaxed) + runs;
  warm_.more[order].store(more < most ? more : most, std::memory_order_relaxed);
}

// After a free that left `warm` runs, more than warm_runs() or with waves: every so often no more
// may stay for waves than the count of warm runs rose and fell by since the last look; and some
// are cooled when they are a quarter over what may stay.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::look_at_waves(unsigned order, int warm) noexcept
  requires cooling_source<Source>
{
  const int always = static_cast<int>(warm_runs(order));
  int more = warm_.more[order].load(std::memory_order_relaxed);
  if (more != 0) {
    int highest = warm_.highest[order].load(std::memory_order_relaxed);
    if (warm > highest) {
      highest = warm;
      warm_.highest[order].store(warm, std::memory_order_relaxed);
    }
    const int frees = warm_.frees[order].load(std::memory_order_relaxed) + 1;
    const bool look = frees > 2 * (always + more);
    warm_.frees[order].store(look ? 0 : frees, std::memory_order_relaxed);
    if (look) {
      const int used = highest - warm_.least[order].exchange(warm, std::memory_order_relaxed);
      warm_.highest[order].store(warm, std::memory_order_relaxed);
      if (used < always + more) {
        more = used > always ? used - always : 0;
        warm_.more[order].store(more, std::memory_order_relaxed);
      }
    }
  }
  const int keep = always + more;
  if (warm >= keep + keep / 4)
    cool_surplus(order, static_cast<unsigned>(warm - keep));
}

// `surplus` warm runs of `order` become cold, 32 at most: those under the warm_runs() that were
// freed last. However many stay, it touches no others. Another thread meanwhile finds fewer free
// runs than there are, and takes an older, a cold or a fresh one.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::cool_surplus(unsigned order,
                                                             unsigned surplus) noexcept
  requires cooling_source<Source>
{
  constexpr unsigned most_at_once = 32;
  word ours[most_at_once];
  word first = no_page, last = no_page; // of those freed last, in their order
  for (unsigned n = warm_runs(order); n != 0; --n) {
    const word i = pop(order);
    if (i == no_page)
      break;
    if (first == no_page)
      first = i;
    else
      store_link(last, i + 1);
    last = i;
  }
  unsigned count = 0;
  for (; count < surplus && count < most_at_once; ++count) {
    ours[count] = pop(order);
    if (ours[count] == no_page)
      break;
  }
  if (first != no_page)
    push_chain(order, first, last);
  if (count == 0)
    return;
  warm_.of[order].fetch_sub(static_cast<int>(count), std::memory_order_relaxed);
  warm_.lost[order].fetch_add(static_cast<int>(count), std::memory_order_relaxed);
  // Neighbors together: runs that were freed one after the other often are.
  const word run = word{1} << order;
  word from = ours[0], until = from + run;
  for (unsigned n = 1; n <= count; ++n) {
    if (n < count && ours[n] == until) {
      until += run;
    } else if (n < count && ours[n] + run == from) {
      from = ours[n];
    } else {
      source_.cool(page(from), (until - from) * page_bytes);
      if (n < count) {
        from = ours[n];
        until = from + run;
      }
    }
  }
  // Who freed the last other run of a chunk meanwhile didn't find these, and left the chunk here.
  guard g(lock_);
  for (unsigned n = 0; n < count; ++n)
    push(order + chunk_orders, ours[n]);
  for (unsigned n = 0; n < count; ++n) {
    const word chunk = chunk_of(ours[n]);
    bool looked_at = false;
    for (unsigned k = 0; k < n && !looked_at; ++k)
      looked_at = chunk_of(ours[k]) == chunk;
    if (!looked_at)
      give_back(chunk);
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
    const word i = pop_free(o);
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
  if constexpr (cooling_source<Source>)
    if (o < chunk_orders && cools(o))
      taken_again(o, static_cast<int>(chunk_pages >> o));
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

// Pages [i, end), which no one has ever held, cut into runs aligned to their sizes and pushed on
// their orders' stacks, the cold ones where there are any.
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::recycle(word i, word end) noexcept {
  while (i < end) {
    auto k = static_cast<unsigned>(std::countr_zero(i)); // i > 0: index 0 is a header
    const auto fit = static_cast<unsigned>(std::bit_width(end - i) - 1); // 2^fit <= end - i
    if (k > fit)
      k = fit;
    if (k > chunk_orders - 1)
      k = chunk_orders - 1;
    push(cools(k) ? k + chunk_orders : k, i);
    i += word{1} << k;
  }
}

// Under the lock: where nobody holds a page of `chunk` (its first index), makes it the spare, or
// gives it back if the spare is wholly free too and every page of it is on the stacks. Only then
// are they walked: no client that comes and goes can have that done at each of its turns. The
// caller pushed a run of the chunk under this same lock, so the chunk is still the heap's: its
// header may be read. (Once it has gone back, those bytes are Source's or somebody else's.)
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
void chunk_page_heap<Sync, Source, ChunkBytes>::give_back(word chunk) noexcept {
  // The current chunk is never given back nor made the spare (its tail is not on the
  // stacks until it retires, and then grow() tries it again), and the spare stays the spare.
  if (chunk == spare_ || chunk == chunk_of(bump_.load(std::memory_order_relaxed) - 1))
    return;
  const auto in_use = [&](word of) {
    return header_of(of).held.load(std::memory_order_relaxed) != 0;
  };
  if (in_use(chunk)) // whoever frees the last run of it asks
    return;
  // A spare in use is replaced: whoever frees the last run of it asks for it again.
  if (spare_ == 0 || in_use(spare_)) {
    spare_ = chunk;
    return;
  }
  word tops[stacks];
  std::size_t found = 0;
  for (unsigned o = 0; o < stacks; ++o) {
    tops[o] = take_all(o);
    for (word t = tops[o]; t != 0; t = load_link(t - 1))
      if (chunk_of(t - 1) == chunk)
        found += std::size_t{1} << order_of(o);
  }
  // Else another thread has some: it takes them, or cools them and asks again (this header's
  // comment says when nobody does).
  const bool give = found == data_pages;
  // Every run goes back but the given chunk's, one chain per order.
  for (unsigned o = 0; o < stacks; ++o) {
    word first = no_page, last = no_page;
    for (word t = tops[o]; t != 0;) {
      const word i = t - 1;
      t = load_link(i);
      if (give && chunk_of(i) == chunk) {
        if constexpr (cooling_source<Source>)
          if (cools(o)) {
            warm_.of[o].fetch_sub(1, std::memory_order_relaxed);
            warm_.lost[o].fetch_add(1, std::memory_order_relaxed);
          }
        continue;
      }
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
  for (unsigned o = 0; o < stacks; ++o) {
    // A walk racing pops and pushes may read a stale link: the bound ends it.
    std::size_t runs = 0;
    for (word t = heads_[o].load(std::memory_order_acquire) & index_mask; t != 0 && runs < taken;
         t = load_link(t - 1), ++runs)
      free += std::size_t{1} << order_of(o);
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
