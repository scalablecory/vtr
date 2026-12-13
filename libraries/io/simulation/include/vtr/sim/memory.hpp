// Memory provider with fault injection: wraps another provider and fails allocations with
// a given probability or after a given count, to test exhaustion paths deterministically.
#pragma once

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

private:
  Inner* inner_;
  rng* rng_;
  std::size_t count_ = 0;    // successful allocations so far
  std::size_t injected_ = 0; // faults injected so far
};

} // namespace vtr::sim
