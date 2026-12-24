// Addresses with no memory behind them, for a hosted test of a span too large to allocate:
// one that only computes with the span's size and addresses. Reading or writing there
// crashes.
#pragma once

#include <cstddef>

namespace vtr::testing {

// `size` bytes of address space, given back with the object. data() is null when the system
// refused them.
class reserved_addresses {
public:
  explicit reserved_addresses(std::size_t size) noexcept;
  ~reserved_addresses();
  reserved_addresses(const reserved_addresses&) = delete;
  reserved_addresses& operator=(const reserved_addresses&) = delete;
  [[nodiscard]] std::byte* data() const noexcept { return static_cast<std::byte*>(base_); }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
  void* base_;
  std::size_t size_;
};

} // namespace vtr::testing
