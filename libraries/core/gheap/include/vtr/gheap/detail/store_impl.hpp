// segment_store's members (store.hpp, included at its end).
#pragma once

#include <vtr/gheap/store.hpp>

namespace vtr::gheap {

template <alloc::paging_provider Provider, class Policy>
segment_store<Provider, Policy>::~segment_store() {
  purge_all();
  VTR_ASSERT(stats_.segments == 0 && stats_.large_blocks == 0);
  map_.release(*provider_);
}

// ---- the provider

template <alloc::paging_provider Provider, class Policy>
std::size_t segment_store<Provider, Policy>::page_for(std::size_t bytes) const noexcept {
  const std::size_t smallest = provider_->page_size();
  // Asked once, as a provider may read the system's settings to answer.
  const alloc::page_size_set sizes = provider_->page_sizes();
  for (std::size_t page = sizes.largest_up_to(bytes); page > smallest;
       page = sizes.largest_up_to(page - 1))
    if (round_to(bytes, page) - bytes <= bytes / 8)
      return page;
  return smallest;
}

template <alloc::paging_provider Provider, class Policy>
auto segment_store<Provider, Policy>::obtain(std::size_t bytes, std::size_t align) noexcept -> run {
  run got;
  bool refused_huge = false;
  {
    const guard hold(provider_lock_);
    const std::size_t page = page_for(bytes);
    const std::size_t aligned = align > page ? align : page;
    const auto granted = provider_->allocate_huge(round_to(bytes, page), aligned, page);
    if (!granted)
      return {};
    got = {granted->memory.data(), granted->memory.size(), aligned};
    refused_huge = granted->page_bytes < page;
  }
  if (refused_huge) {
    const guard hold(lock_);
    ++stats_.huge_refusals;
  }
  held_.fetch_add(got.bytes, std::memory_order_relaxed);
  return got;
}

template <alloc::paging_provider Provider, class Policy>
void segment_store<Provider, Policy>::release(run memory) noexcept {
  held_.fetch_sub(memory.bytes, std::memory_order_relaxed);
  const guard hold(provider_lock_);
  provider_->deallocate({memory.base, memory.bytes}, memory.align);
}

template <alloc::paging_provider Provider, class Policy>
bool segment_store<Provider, Policy>::return_pages(std::span<std::byte> pages) noexcept {
  const guard hold(provider_lock_);
  if (keeps_pages_ || !provider_->decommit(pages)) {
    keeps_pages_ = true;
    return false;
  }
  returned_.fetch_add(pages.size(), std::memory_order_relaxed);
  return true;
}

template <alloc::paging_provider Provider, class Policy>
std::byte* segment_store<Provider, Policy>::allocate_permanent(std::size_t bytes) noexcept {
  const std::size_t page = provider_->page_size();
  const auto got = locked_provider{*this}.allocate(round_to(bytes, page), page);
  const guard hold(lock_);
  if (!got) {
    ++stats_.refusals;
    return nullptr;
  }
  stats_.overhead += got->size();
  return got->data();
}

// ---- the cache

template <alloc::paging_provider Provider, class Policy>
auto segment_store<Provider, Policy>::uncache(std::size_t index) noexcept -> run {
  const run memory = cache_[index].memory;
  for (--cached_; index < cached_; ++index)
    cache_[index] = cache_[index + 1];
  stats_.cached -= memory.bytes;
  return memory;
}

template <alloc::paging_provider Provider, class Policy>
auto segment_store<Provider, Policy>::take(std::size_t bytes, std::size_t align, fit how) noexcept
    -> run {
  {
    const guard hold(lock_);
    // The most recent run that will do: its memory is the likeliest to be in a cache still.
    for (std::size_t i = cached_; i-- > 0;) {
      const run found = cache_[i].memory;
      const bool fits = how == fit::exact
                            ? found.bytes == bytes && found.align == align
                            : found.bytes >= bytes && found.bytes - bytes <= bytes / 4 &&
                                  reinterpret_cast<std::uintptr_t>(found.base) % align == 0;
      if (fits)
        return uncache(i);
    }
  }
  run got = obtain(bytes, align);
  // Refused, while the cache has memory that would do: it goes back, the oldest first.
  while (got.base == nullptr && drop_oldest(true))
    got = obtain(bytes, align);
  // As at a small block's new page: a program of large blocks alone gives memory back too.
  if (how == fit::roomy)
    purge(1);
  return got;
}

template <alloc::paging_provider Provider, class Policy>
void segment_store<Provider, Policy>::give(run memory) noexcept {
  for (run out; out.base != memory.base; release(out)) {
    const guard hold(lock_);
    if (memory.bytes > options_.cache_bytes || over_target()) {
      out = memory;
    } else if (cached_ == cache_runs || stats_.cached + memory.bytes > options_.cache_bytes) {
      out = uncache(0);
    } else {
      cache_[cached_++] = {.memory = memory, .since_ms = now_ms()};
      stats_.cached += memory.bytes;
      return;
    }
  }
}

template <alloc::paging_provider Provider, class Policy>
bool segment_store<Provider, Policy>::drop_oldest(bool any) noexcept {
  run out;
  {
    const guard hold(lock_);
    if (cached_ == 0 || !(any || due(cache_[0], now_ms())))
      return false;
    out = uncache(0);
  }
  release(out);
  return true;
}

template <alloc::paging_provider Provider, class Policy>
more segment_store<Provider, Policy>::purge(std::size_t runs) noexcept {
  while (runs > 0 && drop_oldest(false))
    --runs;
  const guard hold(lock_);
  if (cached_ == 0)
    return more::none;
  // With runs left to drop, the oldest was just found waiting.
  return runs == 0 && due(cache_[0], now_ms()) ? more::now : more::later;
}

template <alloc::paging_provider Provider, class Policy>
void segment_store<Provider, Policy>::purge_all() noexcept {
  while (drop_oldest(true)) {
  }
}

// ---- what is out

template <alloc::paging_provider Provider, class Policy>
bool segment_store<Provider, Policy>::record(run got, std::uintptr_t word) noexcept {
  const auto base = reinterpret_cast<std::uintptr_t>(got.base);
  bool in = false;
  if constexpr (sync::is_concurrent) {
    locked_provider tables{*this};
    in = map_.insert(base, word, tables);
  } else {
    in = map_.insert(base, word, *provider_);
  }
  if (!in)
    ++stats_.refusals;
  return in;
}

template <alloc::paging_provider Provider, class Policy>
void* segment_store<Provider, Policy>::allocate_large(std::size_t bytes,
                                                      std::size_t align) noexcept {
  const std::size_t aligned = align > segment_bytes ? align : segment_bytes;
  run got;
  if (bytes <= alloc::max_request && aligned <= alloc::max_request)
    got = take(bytes, aligned, fit::roomy);
  {
    const guard hold(lock_);
    if (got.base == nullptr) {
      ++stats_.refusals;
      return nullptr;
    }
    if (record(got, got.bytes | static_cast<unsigned>(std::countr_zero(got.align)))) {
      ++stats_.large_blocks;
      stats_.large_bytes += got.bytes;
      return got.base;
    }
  }
  give(got);
  return nullptr;
}

template <alloc::paging_provider Provider, class Policy>
std::uintptr_t segment_store<Provider, Policy>::large_word(const void* block) const noexcept {
  const std::uintptr_t word = map_.find(reinterpret_cast<std::uintptr_t>(block));
  if (word == map_.absent || word == segment_word)
    vtr::panic("gheap: not a block of this heap, or freed twice");
  return word;
}

template <alloc::paging_provider Provider, class Policy>
void segment_store<Provider, Policy>::deallocate_large(void* block) noexcept {
  std::uintptr_t word;
  {
    const guard hold(lock_);
    word = large_word(block);
    map_.erase(reinterpret_cast<std::uintptr_t>(block));
    --stats_.large_blocks;
    stats_.large_bytes -= bytes_in(word);
  }
  give({static_cast<std::byte*>(block), bytes_in(word), std::size_t{1} << (word & 63)});
}

template <alloc::paging_provider Provider, class Policy>
std::byte* segment_store<Provider, Policy>::take_segment() noexcept {
  const run got = take(segment_bytes, segment_bytes, fit::exact);
  {
    const guard hold(lock_);
    if (got.base == nullptr) {
      ++stats_.refusals;
      return nullptr;
    }
    if (!Policy::hardening::checks || record(got, segment_word)) {
      ++stats_.segments;
      return got.base;
    }
  }
  give(got);
  return nullptr;
}

template <alloc::paging_provider Provider, class Policy>
void segment_store<Provider, Policy>::give_segment(std::byte* memory) noexcept {
  {
    const guard hold(lock_);
    if constexpr (Policy::hardening::checks)
      map_.erase(reinterpret_cast<std::uintptr_t>(memory));
    --stats_.segments;
  }
  give({memory, segment_bytes, segment_bytes});
}

template <alloc::paging_provider Provider, class Policy>
store_stats segment_store<Provider, Policy>::stats() const noexcept {
  const guard hold(lock_);
  store_stats now = stats_;
  now.held = held_.load(std::memory_order_relaxed);
  now.returned = returned_.load(std::memory_order_relaxed);
  now.overhead += map_.table_bytes(*provider_);
  return now;
}

} // namespace vtr::gheap
