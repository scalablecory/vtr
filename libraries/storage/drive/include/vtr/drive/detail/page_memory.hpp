// Whole pages from alloc::pages that one object has for a while.
#pragma once

#include <cstddef>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>

namespace vtr::drive::detail {

class page_memory {
public:
  page_memory() noexcept = default;
  // Empty when there is no memory for `bytes` (not 0).
  explicit page_memory(std::size_t bytes)
      : bytes_(static_cast<std::byte*>(alloc::pages::allocate(bytes))),
        size_(bytes_ == nullptr ? 0 : bytes) {}
  page_memory(page_memory&& from) noexcept
      : bytes_(std::exchange(from.bytes_, nullptr)), size_(std::exchange(from.size_, 0)) {}
  page_memory& operator=(page_memory&& from) noexcept {
    std::swap(bytes_, from.bytes_);
    std::swap(size_, from.size_);
    return *this;
  }
  ~page_memory() { release(); }

  [[nodiscard]] std::span<std::byte> bytes() const noexcept { return {bytes_, size_}; }
  // Gives it back.
  void release() noexcept {
    if (bytes_ != nullptr)
      alloc::pages::deallocate(bytes_, size_);
    leak();
  }
  // Never gives it back: a device may write to it still.
  void leak() noexcept {
    bytes_ = nullptr;
    size_ = 0;
  }

private:
  std::byte* bytes_ = nullptr;
  std::size_t size_ = 0;
};

} // namespace vtr::drive::detail
