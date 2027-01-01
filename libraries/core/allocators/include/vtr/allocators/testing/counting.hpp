// For tests: an allocator that counts what a class takes and gives back.
//
//   vtr::alloc::testing::counting<> memory;
//   playlist evening(memory);        // or a container, through allocator_ref
//   CHECK_EQ(memory.out(), 0);       // after its end: all given back
#pragma once

#include <cstddef>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc::testing {

// Memory from `Memory`, counted. For one thread, and it must outlive what uses it. Giving
// back more blocks or bytes than are out panics.
template <allocator Memory = default_pool>
class counting {
public:
  static constexpr bool can_refuse = alloc::can_refuse<Memory>;

  counting() noexcept = default;
  explicit counting(Memory memory) noexcept : memory_(memory) {}
  counting(const counting&) = delete;
  counting& operator=(const counting&) = delete;

  void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    void* block = memory_.allocate(bytes, align);
    if constexpr (can_refuse)
      if (!block)
        return nullptr;
    ++taken_;
    ++out_;
    bytes_out_ += bytes;
    return block;
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align = natural) noexcept {
    if (!block)
      return;
    VTR_ASSERT(out_ > 0 && bytes_out_ >= bytes);
    --out_;
    bytes_out_ -= bytes;
    memory_.deallocate(block, bytes, align);
  }

  // Blocks that are out now, and their bytes as they were asked for.
  [[nodiscard]] std::size_t out() const noexcept { return out_; }
  [[nodiscard]] std::size_t bytes_out() const noexcept { return bytes_out_; }
  // Blocks handed out since the start.
  [[nodiscard]] std::size_t taken() const noexcept { return taken_; }

private:
  [[no_unique_address]] Memory memory_{};
  std::size_t out_ = 0;
  std::size_t bytes_out_ = 0;
  std::size_t taken_ = 0;
};

} // namespace vtr::alloc::testing
