// A program's general heap (system_heap.hpp) over pages and entropy of its own, in a line:
//
//   using heap = vtr::gheap::heap_over<my_pages, my_random_source>;
//
// (pages_in.hpp makes the pages from an array.) The same types are the same heap in the whole
// program, made at its first use; other ones are another heap beside it, with pages of its
// own. Three things of an operating system it does not know: it registers no fork handlers, a
// thread that waits for its lock spins and gives up no processor time, and it reads no clock,
// so free memory goes back at the next allocation that needs a new page or at collect(), and
// does not wait a second for its next use. The ready heaps (`general_heap` of gheap-linux and
// gheap-windows) know them: take one of those where there is one.
//
// On several processors without an operating system the build says how many
// (VTR_ALLOC_MAX_CPUS, <vtr/allocators/pool.hpp>): without that the heap has no locks.
#pragma once

#include <cstddef>
#include <span>
#include <type_traits>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::gheap {

namespace heap_over_detail {

// Pages as a paging_provider: itself, or in a mapped_provider of its page size.
template <class Pages>
struct paged {
  static_assert(
      !requires(Pages& pages, std::span<std::byte> span) { pages.decommit(span); },
      "Pages with a decommit() are a paging_provider: they need page_sizes() and "
      "allocate_huge() too, all noexcept (<vtr/allocators/paging.hpp>)");
  using type = alloc::mapped_provider<Pages, alloc::page_size_set{Pages().page_size()}>;
};
template <alloc::paging_provider Pages>
struct paged<Pages> {
  using type = Pages;
};

template <class Pages, class Entropy, class Policy>
struct system {
  using provider = typename paged<Pages>::type;
  using policy = Policy;
  static_assert(std::is_trivially_destructible_v<Pages>,
                "the heap lives until the program has ended, and so do its Pages");
  static provider& memory() noexcept {
    static constinit Pages pages;
    if constexpr (std::is_same_v<provider, Pages>) {
      return pages;
    } else {
      static constinit provider mapped(pages);
      return mapped;
    }
  }
  static typename policy::hardening::seed keys() noexcept {
    Entropy source;
    typename policy::hardening::seed drawn(0, 0);
    if (!random::make_key(source, drawn))
      vtr::panic("heap_over: no entropy");
    return drawn;
  }
};

} // namespace heap_over_detail

// `Pages` and `Entropy` are types that need no argument: the heap makes its own object of
// each, `Pages` once, as a constant expression and never destroyed. So whatever a second
// object of `Pages` would hand out must not be the same bytes. A plain memory_provider will do
// when its page_size() is a constant; what it hands out has to be mapped in pages of that size.
// Entropy has `bool fill(std::span<std::byte>)`, false when it has nothing: that panics at the
// heap's first use.
template <alloc::memory_provider Pages, random::entropy_source Entropy,
          class Policy = heap_policy<>>
using heap_over = system_heap<heap_over_detail::system<Pages, Entropy, Policy>>;

} // namespace vtr::gheap
