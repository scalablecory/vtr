// What the heap's tests share: a paging_provider that knows every run it has out and refuses
// on request, a clock the test moves, and every policy a build can select.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>
#include <vtr/allocators/paging.hpp>
#include <vtr/gheap/heap.hpp>
#include <vtr/testing/testing.hpp>

namespace gheap_test {

using namespace vtr;

// Runs from the C library. Checks that each comes back, whole and with its alignment.
class recording_provider {
public:
  static constexpr std::size_t base_page = 4096;
  alloc::page_size_set sizes{base_page, alloc::huge_page_2m};
  std::size_t fail_after = SIZE_MAX; // runs granted before every later request fails
  bool refuse_huge = false;          // huge requests are granted in base pages
  bool take_pages = true;            // decommit's answer
  std::size_t granted = 0, decommitted = 0, requests = 0, offers = 0;

  recording_provider() = default;
  recording_provider(const recording_provider&) = delete;
  recording_provider& operator=(const recording_provider&) = delete;
  ~recording_provider() {
    if (!out_.empty())
      vtr::panic("a run never came back");
  }

  std::expected<std::span<std::byte>, alloc::alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    ++requests;
    if (bytes == 0)
      return std::unexpected(alloc::alloc_error::bad_size);
    if (granted >= fail_after || bytes > std::size_t{1} << 40)
      return std::unexpected(alloc::alloc_error::out_of_memory);
    auto* const base = static_cast<std::byte*>(
        std::aligned_alloc(align < base_page ? base_page : align, alloc::align_up(bytes, align)));
    if (base == nullptr)
      return std::unexpected(alloc::alloc_error::out_of_memory);
    ++granted;
    out_[base] = {bytes, align};
    held_ += bytes;
    return std::span<std::byte>(base, bytes);
  }
  std::expected<alloc::backed_run, alloc::alloc_error>
  allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
    if (const auto refused = alloc::huge_request_error(bytes, align, page, base_page))
      return std::unexpected(*refused);
    const auto run = allocate(bytes, align);
    if (!run)
      return std::unexpected(run.error());
    return alloc::backed_run{*run, refuse_huge ? base_page : page};
  }
  void deallocate(std::span<std::byte> run, std::size_t align) noexcept {
    const auto found = out_.find(run.data());
    if (found == out_.end() || found->second.bytes != run.size() || found->second.align != align)
      vtr::panic("a run came back otherwise than it was given");
    held_ -= run.size();
    out_.erase(found);
    std::free(run.data());
  }
  bool decommit(std::span<std::byte> pages) noexcept {
    VTR_ASSERT(alloc::whole_pages(pages, base_page));
    ++offers;
    if (take_pages) {
      std::memset(pages.data(), 0, pages.size());
      decommitted += pages.size();
    }
    return take_pages;
  }
  [[nodiscard]] static std::size_t page_size() noexcept { return base_page; }
  [[nodiscard]] alloc::page_size_set page_sizes() const noexcept { return sizes; }
  [[nodiscard]] std::size_t held() const noexcept { return held_; }
  [[nodiscard]] std::size_t runs() const noexcept { return out_.size(); }

private:
  struct one_run {
    std::size_t bytes, align;
  };
  std::map<std::byte*, one_run> out_;
  std::size_t held_ = 0;
};
static_assert(alloc::paging_provider<recording_provider>);

struct test_clock {
  static inline std::uint64_t now = 0;
  static std::uint64_t now_ms() noexcept { return now; }
};

template <class Policy>
constexpr typename Policy::hardening::seed test_seed() {
  if constexpr (Policy::hardening::checks)
    return typename Policy::hardening::seed(0x6b8b4567327b23c6u, 0x643c986966334873u);
  else
    return {};
}

// A provider, a store over it and one heap.
template <class Policy>
struct one_heap {
  using store_type = gheap::segment_store<recording_provider, Policy>;
  using heap_type = gheap::heap<store_type>;
  recording_provider provider;
  store_type store;
  heap_type heap{store};
  explicit one_heap(gheap::store_options options = {})
      : store(provider, test_seed<Policy>(), options) {}
};

// Calls run.operator()<Policy>() for each sync, hardening and shape.
template <class F>
void every_policy(F run) {
  using namespace gheap;
  run.template operator()<heap_policy<alloc::local, no_hardening, huge_page_shape>>();
  run.template operator()<heap_policy<alloc::local, hardened, small_shape>>();
  run.template operator()<heap_policy<alloc::concurrent, no_hardening, small_shape>>();
  run.template operator()<heap_policy<alloc::concurrent, hardened, huge_page_shape>>();
}

} // namespace gheap_test
