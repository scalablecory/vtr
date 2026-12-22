// Memory with fault injection, to test exhaustion paths deterministically:
//   - faulty_provider wraps a memory provider (alloc::memory_provider) and fails its
//     allocations with a given probability or after a given count: the provider contract's
//     tests. Over a paging_provider (<vtr/allocators/paging.hpp>) it is one too, and can
//     also refuse the huge pages of a huge request, or a decommit.
//   - faulty_allocator wraps an allocator of the family (alloc::allocator, a page source
//     such as alloc::pages) and refuses runs with a seeded probability, after a count, or
//     beyond a number of pages held, until recover(): the A of a twin's pools (decision 0113
//     item 11), so a twin shows a refused page as back-pressure (a dropped SYN, a receive
//     buffer not posted) and the stack's recovery once pages return. It counts what it
//     holds, so a test checks that every page came back.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

// A memory_provider over `Inner`; `inner` and `r` must outlive it.
template <vtr::alloc::memory_provider Inner>
class faulty_provider {
public:
  faulty_provider(Inner& inner, rng& r) noexcept : inner_(&inner), rng_(&r) {}

  double failure_probability = 0.0; // each allocation fails with this probability
  // Successful allocations before every later one fails.
  std::size_t fail_after = static_cast<std::size_t>(-1);

  // out_of_memory when a fault is injected (counted), else the inner provider's result.
  std::expected<std::span<std::byte>, vtr::alloc::alloc_error> allocate(std::size_t n,
                                                                        std::size_t a) noexcept {
    if (count_ >= fail_after || rng_->chance(failure_probability)) {
      ++injected_;
      return std::unexpected(vtr::alloc::alloc_error::out_of_memory);
    }
    auto r = inner_->allocate(n, a);
    if (r)
      ++count_;
    return r;
  }
  void deallocate(std::span<std::byte> s, std::size_t a) noexcept { inner_->deallocate(s, a); }
  [[nodiscard]] std::size_t page_size() const noexcept { return inner_->page_size(); }
  [[nodiscard]] std::size_t injected_failures() const noexcept { return injected_; }

  double huge_refusal_probability = 0.0; // a huge request gets base pages with this one
  bool refuse_decommit = false;          // decommit keeps the pages and returns false

  [[nodiscard]] vtr::alloc::page_size_set page_sizes() const noexcept
    requires vtr::alloc::paging_provider<Inner>
  {
    return inner_->page_sizes();
  }
  // Fails as allocate does, in the same count. A refused huge request (counted apart) still
  // gives the memory, aligned as asked for, with page_size() as its page size.
  std::expected<vtr::alloc::backed_run, vtr::alloc::alloc_error>
  allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept
    requires vtr::alloc::paging_provider<Inner>
  {
    if (const auto refused = vtr::alloc::huge_request_error(bytes, align, page, page_size()))
      return std::unexpected(*refused);
    if (page > page_size() && rng_->chance(huge_refusal_probability)) {
      ++huge_refusals_;
      const auto run = allocate(bytes, align > page ? align : page);
      if (!run)
        return std::unexpected(run.error());
      return vtr::alloc::backed_run{*run, page_size()};
    }
    if (count_ >= fail_after || rng_->chance(failure_probability)) {
      ++injected_;
      return std::unexpected(vtr::alloc::alloc_error::out_of_memory);
    }
    auto run = inner_->allocate_huge(bytes, align, page);
    if (run)
      ++count_;
    return run;
  }
  // Inner's answer, or false when `refuse_decommit` says so. A span the inner provider
  // would panic on panics here either way.
  bool decommit(std::span<std::byte> span) noexcept
    requires vtr::alloc::paging_provider<Inner>
  {
    VTR_ASSERT(vtr::alloc::whole_pages(span, page_size()));
    ++decommits_;
    return !refuse_decommit && inner_->decommit(span);
  }
  // Huge requests given base pages by the schedule so far.
  [[nodiscard]] std::size_t huge_refusals() const noexcept { return huge_refusals_; }
  // Calls of decommit so far, refused or not.
  [[nodiscard]] std::size_t decommits() const noexcept { return decommits_; }

private:
  Inner* inner_;
  rng* rng_;
  std::size_t count_ = 0;         // successful allocations so far
  std::size_t injected_ = 0;      // faults injected so far
  std::size_t huge_refusals_ = 0; // huge requests given base pages
  std::size_t decommits_ = 0;     // calls of decommit
};

// An allocator of the family over `Inner` that refuses (returns nullptr) on a schedule
// (this header's comment). Neither copied nor moved: a pool takes it as
// alloc::allocator_ref<faulty_allocator>, so every pool over it shares one schedule and one
// count. Must outlive every pool over it, and every run it gave must come back to it.
template <vtr::alloc::allocator Inner = vtr::alloc::pages>
class faulty_allocator {
public:
  static constexpr std::size_t unlimited = static_cast<std::size_t>(-1);

  // Refuses nothing until a field below is set. `seed` draws the probability's refusals,
  // so one seed gives one schedule.
  explicit faulty_allocator(std::uint64_t seed, Inner inner = Inner{}) noexcept
      : inner_(inner), rng_(seed) {}
  faulty_allocator(const faulty_allocator&) = delete;
  faulty_allocator& operator=(const faulty_allocator&) = delete;

  // Each run is refused with this probability (drawn from the seed). Set by the test.
  double failure_probability = 0.0;
  // Runs granted (since construction or recover()) before every later one is refused.
  std::size_t fail_after = unlimited;
  // The most pages (alloc::page_bytes) held at once: a run that would hold more is refused.
  // It recovers by itself as runs come back.
  std::size_t page_limit = unlimited;

  // Ends every refusal: no probability, count or page limit; the count starts again.
  void recover() noexcept {
    failure_probability = 0.0;
    fail_after = unlimited;
    page_limit = unlimited;
    granted_ = 0;
  }

  // A run of `bytes` aligned to `align` from Inner, or nullptr when a refusal applies
  // (counted) or Inner refuses.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) noexcept {
    const std::size_t pages = pages_of(bytes);
    if (granted_ >= fail_after || pages_held_ + pages > page_limit ||
        rng_.chance(failure_probability)) {
      ++refusals_;
      return nullptr;
    }
    void* run = inner_.allocate(bytes, align);
    if (run == nullptr)
      return nullptr;
    ++granted_;
    ++runs_held_;
    pages_held_ += pages;
    return run;
  }
  // Gives a run back to Inner, with the size and alignment it was taken with.
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    inner_.deallocate(run, bytes, align);
    --runs_held_;
    pages_held_ -= pages_of(bytes);
  }

  // Runs refused by the schedule so far (not those Inner refused).
  [[nodiscard]] std::size_t refusals() const noexcept { return refusals_; }
  // Runs given out and not yet back, and their pages.
  [[nodiscard]] std::size_t runs_held() const noexcept { return runs_held_; }
  [[nodiscard]] std::size_t pages_held() const noexcept { return pages_held_; }

private:
  static constexpr std::size_t pages_of(std::size_t bytes) noexcept {
    return bytes == 0 ? 1 : (bytes - 1) / vtr::alloc::page_bytes + 1;
  }

  [[no_unique_address]] Inner inner_;
  rng rng_;                    // the probability's draws
  std::size_t granted_ = 0;    // runs granted since construction or recover()
  std::size_t refusals_ = 0;   // runs refused by the schedule
  std::size_t runs_held_ = 0;  // runs out now
  std::size_t pages_held_ = 0; // their pages
};
static_assert(vtr::alloc::allocator<faulty_allocator<>>);

} // namespace vtr::sim
