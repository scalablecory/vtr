// What the heap's tests and its fuzz target share, with no test harness: a paging_provider
// that knows every run it has out and refuses on request, a clock the test moves, and a seed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <map>
#include <span>
#include <vtr/allocators/paging.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/heap.hpp>

namespace gheap_test {

using namespace vtr;

// Runs from the C library. Checks that each comes back, whole and with its alignment.
class recording_provider {
public:
  static constexpr std::size_t base_page = 4096;
  alloc::page_size_set sizes{base_page, alloc::huge_page_2m};
  std::size_t fail_after = SIZE_MAX; // runs granted before every later request fails
  std::size_t refuse_one = SIZE_MAX; // the one request refused, as `requests` counts them
  bool refuse_huge = false;          // huge requests are granted in base pages
  bool take_pages = true;            // decommit's answer
  std::size_t granted = 0, refused = 0, decommitted = 0, requests = 0, offers = 0;

  recording_provider() = default;
  recording_provider(const recording_provider&) = delete;
  recording_provider& operator=(const recording_provider&) = delete;
  ~recording_provider() {
    if (!out_.empty())
      vtr::panic("a run never came back");
  }

  std::expected<std::span<std::byte>, alloc::alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    const std::size_t request = requests++;
    if (bytes == 0)
      return std::unexpected(alloc::alloc_error::bad_size);
    if (granted >= fail_after || request == refuse_one || bytes > std::size_t{1} << 40) {
      ++refused;
      return std::unexpected(alloc::alloc_error::out_of_memory);
    }
    auto* const base = static_cast<std::byte*>(
        aligned(align < base_page ? base_page : align, alloc::align_up(bytes, align)));
    if (base == nullptr) {
      ++refused;
      return std::unexpected(alloc::alloc_error::out_of_memory);
    }
    ++granted;
    out_[base] = {bytes, align};
    held_ += bytes;
    return std::span<std::byte>(base, bytes);
  }
  std::expected<alloc::backed_run, alloc::alloc_error>
  allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
    if (const auto refused_as = alloc::huge_request_error(bytes, align, page, base_page))
      return std::unexpected(*refused_as);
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
    free_aligned(run.data());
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
  // Whether all of `bytes` at `at` is in one run that is out.
  [[nodiscard]] bool backs(const std::byte* at, std::size_t bytes) const noexcept {
    auto after = out_.upper_bound(const_cast<std::byte*>(at));
    if (after == out_.begin())
      return false;
    --after;
    const auto offset = static_cast<std::size_t>(at - after->first);
    return offset <= after->second.bytes && bytes <= after->second.bytes - offset;
  }

private:
#ifdef _WIN32
  static void* aligned(std::size_t align, std::size_t bytes) noexcept {
    return ::_aligned_malloc(bytes, align);
  }
  static void free_aligned(void* base) noexcept { ::_aligned_free(base); }
#else
  static void* aligned(std::size_t align, std::size_t bytes) noexcept {
    return std::aligned_alloc(align, bytes);
  }
  static void free_aligned(void* base) noexcept { std::free(base); }
#endif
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

} // namespace gheap_test
