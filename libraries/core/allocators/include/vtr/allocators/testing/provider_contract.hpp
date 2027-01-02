// Contract suite every memory provider must pass (hosted, native, simulated).
// `p` is a fresh provider with room for four chunks besides a page and a small allocation;
// its chunk is `chunk_size()` where it names one, else its page. The memory_provider
// constraint checks at compile time that deallocate() is noexcept (the concept's Errors);
// the cases check the values allocate() returns, and that the provider takes back what it
// gave in any order and a run of chunks chunk by chunk (decision 0113 item 2). A provider
// with a `used()` count must report what it held before each of those cases once the case
// has freed everything; one without shows memory it keeps only as exhaustion, which a
// provider of fewer than `contract_rounds` chunks reaches.
//
// paging_contract is the second suite, for a provider that is a paging_provider too
// (decision 0205 item 11): page sizes, huge requests, granted or not, and decommit.
#pragma once

#include <cstdint>
#include <cstring>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc::testing {

struct contract_result {
  const char* failure = nullptr; // nullptr when every check passed
};

// Rounds of the out-of-order case: each would keep a chunk in a provider that takes back
// only its most recent allocation.
inline constexpr int contract_rounds = 64;

namespace detail {
template <class P>
std::size_t used_of(const P& p) noexcept {
  if constexpr (requires { p.used(); })
    return p.used();
  else
    return 0;
}
template <class P>
std::size_t chunk_of(const P& p) noexcept {
  if constexpr (requires { p.chunk_size(); })
    return p.chunk_size();
  else
    return p.page_size();
}
inline bool overlap(std::span<const std::byte> a, std::span<const std::byte> b) noexcept {
  return a.data() < b.data() + b.size() && b.data() < a.data() + a.size();
}

// Frees the older of two chunks first, many times over.
template <memory_provider P>
const char* free_out_of_order(P& p, std::size_t chunk) {
  const std::size_t before = used_of(p);
  for (int round = 0; round < contract_rounds; ++round) {
    auto older = p.allocate(chunk, chunk);
    auto newer = p.allocate(chunk, chunk);
    if (!older || !newer)
      return "memory freed out of order was not taken back";
    if (overlap(*older, *newer))
      return "allocations overlap";
    p.deallocate(*older, chunk);
    p.deallocate(*newer, chunk);
  }
  if (used_of(p) != before)
    return "memory freed out of order is still counted as used";
  return nullptr;
}

// Takes a run of four chunks, gives it back chunk by chunk from the lowest, then takes
// four single chunks, which must not overlap one another, and gives them back.
template <memory_provider P>
const char* run_freed_as_chunks(P& p, std::size_t chunk) {
  const std::size_t before = used_of(p);
  auto run = p.allocate(4 * chunk, chunk);
  if (!run || run->size() != 4 * chunk)
    return "run of chunks failed";
  std::memset(run->data(), 0xcd, run->size());
  for (std::size_t i = 0; i < 4; ++i)
    p.deallocate(run->subspan(i * chunk, chunk), chunk);
  if (used_of(p) != before)
    return "a run given back chunk by chunk is still counted as used";
  std::span<std::byte> singles[4];
  for (auto& one : singles) {
    auto s = p.allocate(chunk, chunk);
    if (!s)
      return "chunks of a freed run were not taken back";
    one = *s;
    std::memset(one.data(), 0xef, one.size());
  }
  for (std::size_t i = 0; i < 4; ++i)
    for (std::size_t j = i + 1; j < 4; ++j)
      if (overlap(singles[i], singles[j]))
        return "chunks after a freed run overlap";
  for (auto& one : singles)
    p.deallocate(one, chunk);
  if (used_of(p) != before)
    return "chunks after a freed run are still counted as used";
  return nullptr;
}
} // namespace detail

template <memory_provider P>
contract_result provider_contract(P& p) {
  const std::size_t page = p.page_size();
  if (!is_pow2(page))
    return {"page size is not a power of two"};
  if (p.allocate(0, 8).has_value())
    return {"zero-size allocation succeeded"};
  if (p.allocate(64, 3).has_value())
    return {"non-power-of-two alignment accepted"};
  auto a = p.allocate(page, page);
  if (!a || a->size() != page)
    return {"page allocation failed"};
  if (reinterpret_cast<std::uintptr_t>(a->data()) % page)
    return {"page allocation misaligned"};
  std::memset(a->data(), 0xab, a->size()); // must be writable
  auto b = p.allocate(100, 64);
  if (!b || b->size() != 100 || reinterpret_cast<std::uintptr_t>(b->data()) % 64)
    return {"small aligned allocation failed"};
  if (detail::overlap(*a, *b))
    return {"allocations overlap"};
  p.deallocate(*b, 64);
  p.deallocate(*a, page);
  const std::size_t chunk = detail::chunk_of(p);
  if (const char* f = detail::free_out_of_order(p, chunk))
    return {f};
  if (const char* f = detail::run_freed_as_chunks(p, chunk))
    return {f};
  // Exhaustion reports out_of_memory rather than failing some other way.
  if constexpr (answers_when_out<P>) {
    auto huge = p.allocate(std::size_t{1} << 46, page);
    if (huge.has_value() || huge.error() != alloc_error::out_of_memory)
      return {"impossible allocation did not report out_of_memory"};
  }
  return {};
}

namespace detail {
inline bool aligned(const void* p, std::size_t align) noexcept {
  return reinterpret_cast<std::uintptr_t>(p) % align == 0;
}
inline bool all_bytes(std::span<const std::byte> s, std::byte value) noexcept {
  for (const std::byte b : s)
    if (b != value)
      return false;
  return true;
}

// The two middle pages of four, decommitted: the outer ones keep their contents, the
// middle ones hold what is written after, and the run is still out until it is freed.
template <paging_provider P>
const char* decommit_keeps_the_span(P& p) {
  const std::size_t page = p.page_size(), before = used_of(p);
  auto run = p.allocate(4 * page, page);
  if (!run)
    return "four pages failed";
  std::memset(run->data(), 0x5a, run->size());
  const std::size_t held = used_of(p);
  const std::span<std::byte> middle = run->subspan(page, 2 * page);
  (void)p.decommit(middle);
  if (used_of(p) != held)
    return "decommit gave the span back";
  if (!all_bytes(run->first(page), std::byte{0x5a}) || !all_bytes(run->last(page), std::byte{0x5a}))
    return "decommit changed the pages beside the span";
  std::memset(middle.data(), 0xa5, middle.size());
  if (!all_bytes(middle, std::byte{0xa5}))
    return "a decommitted span does not hold what is written to it";
  p.deallocate(*run, page);
  if (used_of(p) != before)
    return "a run partly decommitted is still counted as used once freed";
  return nullptr;
}

// The error allocate_huge answers with, or nothing when it gave memory (then given back).
template <paging_provider P>
std::optional<alloc_error> huge_refusal(P& p, std::size_t bytes, std::size_t align,
                                        std::size_t page) {
  auto run = p.allocate_huge(bytes, align, page);
  if (!run)
    return run.error();
  p.deallocate(run->memory, align);
  return std::nullopt;
}

// Two huge pages aligned to `align`: memory whether or not `huge` is on offer, aligned to
// it either way, its page size one of the provider's and no larger than asked for.
template <paging_provider P>
const char* huge_run(P& p, std::size_t huge, std::size_t align) {
  const std::size_t before = used_of(p);
  auto beside = p.allocate(p.page_size(), p.page_size());
  auto run = p.allocate_huge(2 * huge, align, huge);
  if (!beside || !run)
    return "a huge request failed with memory left";
  if (run->memory.size() != 2 * huge)
    return "a huge request gave another size";
  if (!aligned(run->memory.data(), huge) || !aligned(run->memory.data(), align))
    return "a huge request's memory is misaligned";
  if (overlap(run->memory, *beside))
    return "a huge request's memory overlaps another allocation";
  if (run->page_bytes > huge ||
      (run->page_bytes != p.page_size() && !p.page_sizes().contains(run->page_bytes)))
    return "a huge request was granted a page size the provider does not have";
  std::memset(run->memory.data(), 0x3c, run->memory.size());
  (void)p.decommit(run->memory.first(huge));
  if (!all_bytes(run->memory.last(huge), std::byte{0x3c}))
    return "decommit of one huge page changed the next";
  std::memset(run->memory.data(), 0xc3, huge);
  if (!all_bytes(run->memory.first(huge), std::byte{0xc3}))
    return "a decommitted huge page does not hold what is written to it";
  p.deallocate(run->memory, align);
  p.deallocate(*beside, p.page_size());
  if (used_of(p) != before)
    return "a huge request's memory is still counted as used once freed";
  return nullptr;
}
} // namespace detail

// `huge` is a page size to ask for, above provider.page_size(); the provider need not have
// it. `provider` has room for a run of two such pages aligned to twice their size, and a
// page.
template <paging_provider P>
contract_result paging_contract(P& provider, std::size_t huge) {
  P& p = provider;
  const std::size_t page = p.page_size();
  if (p.page_sizes().smallest() != page)
    return {"page_size() is not the smallest of page_sizes()"};
  if (const char* f = detail::decommit_keeps_the_span(p))
    return {f};
  if (detail::huge_refusal(p, 0, huge, huge) != alloc_error::bad_size)
    return {"a huge request of no bytes was not bad_size"};
  if (detail::huge_refusal(p, huge + page, huge, huge) != alloc_error::bad_size)
    return {"a huge request of part of a page was not bad_size"};
  if (detail::huge_refusal(p, huge, 3 * page, huge) != alloc_error::bad_alignment)
    return {"a huge request with a bad alignment was not bad_alignment"};
  if (detail::huge_refusal(p, 3 * huge, huge, 3 * huge) != alloc_error::bad_alignment)
    return {"a huge request for a bad page size was not bad_alignment"};
  if (detail::huge_refusal(p, page, page, page / 2) != alloc_error::bad_alignment)
    return {"a huge request below the page size was not bad_alignment"};
  if constexpr (answers_when_out<P>)
    if (detail::huge_refusal(p, std::size_t{1} << 46, huge, huge) != alloc_error::out_of_memory)
      return {"an impossible huge request did not report out_of_memory"};
  if (const char* f = detail::huge_run(p, huge, page))
    return {f};
  if (const char* f = detail::huge_run(p, huge, 2 * huge))
    return {f};
  // The base page is a page size like any other.
  if (detail::huge_refusal(p, page, page, page).has_value())
    return {"a request for the base page size failed"};
  return {};
}

} // namespace vtr::alloc::testing
