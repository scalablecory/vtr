// Contract suite every memory provider must pass (hosted, native, simulated).
// `p` is a fresh provider with room for a page and a small allocation besides.
// The memory_provider constraint checks at compile time that deallocate() is noexcept (the
// concept's Errors); the cases check the values allocate() returns.
#pragma once

#include <cstdint>
#include <cstring>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc::testing {

struct contract_result {
  const char* failure = nullptr; // nullptr when every check passed
};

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
  if (b->data() < a->data() + a->size() && a->data() < b->data() + b->size())
    return {"allocations overlap"};
  p.deallocate(*b, 64);
  p.deallocate(*a, page);
  // Exhaustion reports out_of_memory rather than failing some other way.
  auto huge = p.allocate(std::size_t{1} << 46, page);
  if (huge.has_value() || huge.error() != alloc_error::out_of_memory)
    return {"impossible allocation did not report out_of_memory"};
  return {};
}

} // namespace vtr::alloc::testing
