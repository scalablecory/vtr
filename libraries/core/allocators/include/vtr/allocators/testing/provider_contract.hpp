// Contract suite every memory provider must pass (hosted, native, simulated).
// `p` is a fresh provider with room for four chunks besides a page and a small allocation;
// its chunk is `chunk_size()` where it names one, else its page. The memory_provider
// constraint checks at compile time that deallocate() is noexcept (the concept's Errors);
// the cases check the values allocate() returns, and that the provider takes back what it
// gave in any order and a run of chunks chunk by chunk (decision 0113 item 2). A provider
// with a `used()` count must report what it held before each of those cases once the case
// has freed everything; one without shows memory it keeps only as exhaustion, which a
// provider of fewer than `contract_rounds` chunks reaches.
#pragma once

#include <cstdint>
#include <cstring>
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
  auto huge = p.allocate(std::size_t{1} << 46, page);
  if (huge.has_value() || huge.error() != alloc_error::out_of_memory)
    return {"impossible allocation did not report out_of_memory"};
  return {};
}

} // namespace vtr::alloc::testing
