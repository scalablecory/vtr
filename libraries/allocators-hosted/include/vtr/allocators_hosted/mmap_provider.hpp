// Hosted memory provider: anonymous private mappings (Linux). Separate target so portable
// consumers never link OS code (decision 0009).
#pragma once

#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

class mmap_provider {
public:
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t n,
                                                            std::size_t align) noexcept;
  void deallocate(std::span<std::byte> s, std::size_t align) noexcept;
  [[nodiscard]] std::size_t page_size() const noexcept;
  [[nodiscard]] std::size_t mapped_bytes() const noexcept { return mapped_; }

private:
  std::size_t mapped_ = 0;
};

static_assert(memory_provider<mmap_provider>);

} // namespace vtr::alloc
