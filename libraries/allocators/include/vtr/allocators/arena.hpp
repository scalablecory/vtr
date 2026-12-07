// Bump arena over one region: allocation is a pointer increment, freeing is wholesale
// (reset or rewind to a mark). For request- or connection-scoped lifetimes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

class arena {
public:
  explicit arena(std::span<std::byte> region) noexcept : region_(region) {}

  [[nodiscard]] void* allocate(std::size_t n,
                               std::size_t align = alignof(std::max_align_t)) noexcept {
    VTR_ASSERT(is_pow2(align));
    auto base = reinterpret_cast<std::uintptr_t>(region_.data());
    std::size_t start = align_up(base + used_, align) - base;
    if (start > region_.size() || n > region_.size() - start)
      return nullptr;
    used_ = start + n;
    if (used_ > high_water_)
      high_water_ = used_;
    return region_.data() + start;
  }

  struct mark_t {
    std::size_t used;
  };
  [[nodiscard]] mark_t mark() const noexcept { return {used_}; }
  void rewind(mark_t m) noexcept {
    VTR_ASSERT(m.used <= used_);
    used_ = m.used;
  }
  void reset() noexcept { used_ = 0; }

  [[nodiscard]] std::size_t used() const noexcept { return used_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return region_.size(); }
  [[nodiscard]] std::size_t high_water() const noexcept { return high_water_; }

private:
  std::span<std::byte> region_;
  std::size_t used_ = 0;
  std::size_t high_water_ = 0;
};

} // namespace vtr::alloc
