// Arenas: allocation is a pointer increment, freeing is wholesale.
//
// span_arena: one region given by the caller, with mark and rewind. Single owner.
//
// arena_operations: typed allocation (make, make_array, copy) for every arena handle
// (decision 0100 item 4). An arena runs no destructor, so it makes only trivially
// destructible types: rewinding or releasing it then skips nothing.
//
// arena_allocator, arena_ref, arena_source, owned_arena, block_arenas: arenas lent per
// request or response, for libraries that let their caller choose the memory
// (arena_ref.hpp, included at the end).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

// Typed allocation over an arena handle's allocate(n, align), as a base of each handle
// (span_arena, arena_ref, owned_arena, arena_handle). Each gives nullptr, an empty span or
// std::nullopt when the arena is full, never a throw: a full arena is the caller's sizing,
// answered as a value (a server's 500). What is made lives as long as the arena, or until a
// rewind to a mark taken before it.
struct arena_operations {
  // A T constructed from `args` in the arena, or nullptr when it is full. T must be
  // trivially destructible (a compile error otherwise): the arena runs no destructor. A
  // constructor that throws leaves its bytes in the arena.
  template <class T, class Self, class... Args>
  [[nodiscard]] T* make(this Self&& self,
                        Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make<T> takes trivially destructible types "
                  "(decision 0100 item 4)");
    void* p = self.allocate(sizeof(T), alignof(T));
    return p == nullptr ? nullptr : ::new (p) T(std::forward<Args>(args)...);
  }
  // `count` value-initialized T in the arena; an empty span with a null data() when it is
  // full or the size overflows. The same rule on T as make().
  template <class T, class Self>
  [[nodiscard]] std::span<T>
  make_array(this Self&& self,
             std::size_t count) noexcept(std::is_nothrow_default_constructible_v<T>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make_array<T> takes trivially destructible "
                  "types (decision 0100 item 4)");
    if (count > max_request / sizeof(T))
      return {};
    void* p = self.allocate(count * sizeof(T), alignof(T));
    if (p == nullptr)
      return {};
    T* first = static_cast<T*>(p);
    for (std::size_t i = 0; i < count; ++i)
      ::new (first + i) T();
    return {first, count};
  }
  // A copy of `text` in the arena, or std::nullopt when it is full. Empty text takes no
  // room.
  template <class Self>
  [[nodiscard]] std::optional<std::string_view> copy(this Self&& self,
                                                     std::string_view text) noexcept {
    if (text.empty())
      return std::string_view{};
    auto* p = static_cast<char*>(self.allocate(text.size(), 1));
    if (p == nullptr)
      return std::nullopt;
    std::memcpy(p, text.data(), text.size());
    return std::string_view(p, text.size());
  }
};

class span_arena : public arena_operations {
public:
  explicit span_arena(std::span<std::byte> region) noexcept : region_(region) {}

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

// The arenas lent per request or response (arena_ref, arena_source, owned_arena,
// block_arenas).
#include <vtr/allocators/arena_ref.hpp>
