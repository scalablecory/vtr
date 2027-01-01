// What a general heap asks of a backing-memory provider beyond allocate and deallocate
// (decision 0205 item 11): the page sizes it can back memory with, a request for huge pages,
// and decommit. A provider that has them meets paging_provider, which refines
// memory_provider (provider.hpp); one that does not is still a memory_provider.
// Implementations: Linux (`mmap_provider` and `hugetlb_provider`, in `allocators-hosted`), no
// OS (mapped_provider below, over the platform's provider or the system pages), simulated
// (`sim::faulty_provider`, in `simulation`). Contract suite:
// <vtr/allocators/testing/provider_contract.hpp>, paging_contract.
#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

// Page sizes of the targets with 4 KiB granules: x86-64's and AArch64's larger mappings.
inline constexpr std::size_t huge_page_2m = std::size_t{1} << 21;
inline constexpr std::size_t huge_page_1g = std::size_t{1} << 30;

// A set of page sizes, each a power of two. A structural type, so it can be a template
// argument.
struct page_size_set {
  std::size_t bits = 0; // the sizes, ORed together

  constexpr page_size_set() noexcept = default;
  // Panics (in a constant expression, does not compile) on a size that is no power of two.
  constexpr page_size_set(std::initializer_list<std::size_t> sizes) noexcept {
    for (const std::size_t size : sizes)
      add(size);
  }
  constexpr void add(std::size_t size) noexcept {
    VTR_ASSERT(is_pow2(size));
    bits |= size;
  }
  [[nodiscard]] constexpr bool contains(std::size_t size) const noexcept {
    return is_pow2(size) && (bits & size) != 0;
  }
  // 0 when the set is empty.
  [[nodiscard]] constexpr std::size_t smallest() const noexcept { return bits & (~bits + 1); }
  [[nodiscard]] constexpr std::size_t largest() const noexcept { return std::bit_floor(bits); }
  // The largest size in the set that is at most `limit`, or 0.
  [[nodiscard]] constexpr std::size_t largest_up_to(std::size_t limit) const noexcept {
    if (limit == 0)
      return 0;
    const std::size_t top = std::bit_floor(limit);
    return std::bit_floor(bits & (top | (top - 1)));
  }
  friend constexpr bool operator==(const page_size_set&, const page_size_set&) = default;
};

// What allocate_huge gives.
struct backed_run {
  std::span<std::byte> memory; // the bytes asked for
  // The largest page the provider arranged to back it with: the size asked for, or a smaller
  // one it fell back to. What an operating system does with the request is its own affair
  // (a transparent huge page may still be 4 KiB pages).
  std::size_t page_bytes = 0;
};

// A memory_provider that also:
//   - page_sizes(): says which page sizes it can back memory with now, page_size() the
//     smallest. A hint for choosing a request: what is free may change before it.
//   - allocate_huge(bytes, align, page): `bytes` aligned to the larger of `align` and
//     `page`, whatever backs them, in pages of `page` bytes where it can. Huge pages it
//     does not have are not a failure: it falls back and says so in backed_run::page_bytes.
//     Errors, as values: bad_size when `bytes` is 0 or no multiple of `page`;
//     bad_alignment when `align` or `page` is no power of two, or `page` is below
//     page_size(); out_of_memory when there is no memory of any page size.
//     deallocate(memory, align) takes the run back, whole.
//   - decommit(span): offers the system the pages behind `span`, a whole number of
//     page_size() pages inside a live allocation (anything else is a contract violation).
//     The span stays allocated and can be used again at once, its contents unspecified.
//     True when the pages went back, false when the provider kept them; neither is a
//     failure. In a run of huge pages, a span that is not a whole number of them may break
//     one, or be refused.
// One that never takes pages back may say so when compiled (may_take_pages). None throws.
template <class P>
concept paging_provider =
    memory_provider<P> && requires(P& p, const P& c, std::size_t n, std::span<std::byte> s) {
      { c.page_sizes() } noexcept -> std::same_as<page_size_set>;
      { p.allocate_huge(n, n, n) } noexcept -> std::same_as<std::expected<backed_run, alloc_error>>;
      { p.decommit(s) } noexcept -> std::same_as<bool>;
    };

// Whether P's decommit can ever return true: false for a provider whose `static constexpr bool
// takes_pages` is, so that its users leave out what only pages given back need.
template <paging_provider P>
inline constexpr bool may_take_pages = [] {
  if constexpr (requires { P::takes_pages; })
    return P::takes_pages;
  else
    return true;
}();

// Why allocate_huge refuses these arguments, or nothing. For providers.
constexpr std::optional<alloc_error> huge_request_error(std::size_t bytes, std::size_t align,
                                                        std::size_t page,
                                                        std::size_t smallest_page) noexcept {
  if (!is_pow2(align) || !is_pow2(page) || page < smallest_page)
    return alloc_error::bad_alignment;
  if (bytes == 0 || bytes % page != 0)
    return alloc_error::bad_size;
  return std::nullopt;
}

// Whether `span` is a whole number of pages: decommit's precondition. For providers.
inline bool whole_pages(std::span<const std::byte> span, std::size_t page) noexcept {
  return !span.empty() && reinterpret_cast<std::uintptr_t>(span.data()) % page == 0 &&
         span.size() % page == 0;
}

// A provider with no operating system beneath it, as a paging_provider: `Inner` hands out
// memory the platform has mapped already, in pages of the sizes in `Map` (its smallest the
// provider's page_size()); a platform names its own (`platform::mapped_page_sizes`). A huge
// request is an aligned one, since the mapping is there whether or not it is asked for.
// decommit keeps the pages and returns false: changing the map would split its huge
// entries, and there is no one else to use the memory; give back what is unused with
// deallocate. `inner` must outlive it. As thread-safe as `inner`.
template <memory_provider Inner, page_size_set Map>
class mapped_provider {
public:
  static constexpr bool takes_pages = false; // may_take_pages
  static constexpr bool answers_when_out = alloc::answers_when_out<Inner>;

  constexpr explicit mapped_provider(Inner& inner) noexcept : inner_(&inner) {
    VTR_ASSERT(inner.page_size() == Map.smallest());
  }

  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t bytes,
                                                            std::size_t align) noexcept {
    return inner_->allocate(bytes, align);
  }
  void deallocate(std::span<std::byte> run, std::size_t align) noexcept {
    inner_->deallocate(run, align);
  }
  [[nodiscard]] std::size_t page_size() const noexcept { return Map.smallest(); }
  [[nodiscard]] page_size_set page_sizes() const noexcept { return Map; }
  std::expected<backed_run, alloc_error> allocate_huge(std::size_t bytes, std::size_t align,
                                                       std::size_t page) noexcept {
    if (const auto refused = huge_request_error(bytes, align, page, Map.smallest()))
      return std::unexpected(*refused);
    const auto run = inner_->allocate(bytes, align > page ? align : page);
    if (!run)
      return std::unexpected(run.error());
    return backed_run{*run, Map.largest_up_to(page)};
  }
  bool decommit(std::span<std::byte> span) noexcept {
    VTR_ASSERT(whole_pages(span, Map.smallest()));
    return false;
  }
  // The unit Inner hands out and takes back, where it names one: a run may go back in
  // pieces of it, not in pages.
  [[nodiscard]] std::size_t chunk_size() const noexcept
    requires requires(const Inner& i) { i.chunk_size(); }
  {
    return inner_->chunk_size();
  }
  // Inner's count of the bytes it has out, where it keeps one.
  [[nodiscard]] std::size_t used() const noexcept
    requires requires(const Inner& i) { i.used(); }
  {
    return inner_->used();
  }

private:
  Inner* inner_;
};

} // namespace vtr::alloc
