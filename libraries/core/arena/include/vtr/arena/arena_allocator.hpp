// A standard container whose memory is an arena, for elements that an arena_vector does not
// take: those with a destructor, as a task or a std::string has one.
//
//   alloc::arena_std_vector<vtr::task<world>> reads(arena);
//   reads.reserve(ids.size());
//
// The container runs the destructors of its elements as always, and has to go before the
// arena gives its memory back. A container that grows leaves its old pieces in the arena, so
// reserve what is known. What it gives back is free again at once only when it is the
// arena's newest piece.
//
// For plain values arena_vector (vtr/arena/arena_vector.hpp) is smaller, and tells of memory
// that has run out by a value; this one throws std::bad_alloc, as a container's allocator
// has to.
#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/arena/arena.hpp>
#if __STDC_HOSTED__
#include <vector>
#endif

namespace vtr::alloc {

// A standard Allocator over an arena, which must outlive every container that uses it.
template <class T>
class arena_allocator {
public:
  using value_type = T;
  using is_always_equal = std::false_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;

  // Implicit, so that a container is made from the arena itself.
  arena_allocator(arena& memory) noexcept // NOLINT(google-explicit-constructor)
      : memory_(&memory) {}
  template <class U>
  arena_allocator(const arena_allocator<U>& other) noexcept // NOLINT(google-explicit-constructor)
      : memory_(&other.memory()) {}

  // Throws: std::bad_alloc when the arena has no memory, or for more than max_request bytes.
  [[nodiscard]] T* allocate(std::size_t count) {
    void* const at = count > max_request / sizeof(T)
                         ? nullptr
                         : memory_->allocate(count * sizeof(T), alignof(T));
    if (at == nullptr) [[unlikely]]
      refuse();
    return static_cast<T*>(at);
  }
  void deallocate(T* first, std::size_t count) noexcept {
    (void)memory_->shrink(first, count * sizeof(T), 0); // nothing when it is not the newest
  }

  [[nodiscard]] arena& memory() const noexcept { return *memory_; }
  template <class U>
  bool operator==(const arena_allocator<U>& other) const noexcept {
    return memory_ == &other.memory();
  }

private:
  [[noreturn, gnu::cold, gnu::noinline]] static void refuse() { throw std::bad_alloc(); }
  arena* memory_;
};

#if __STDC_HOSTED__
// A std::vector in an arena: `arena_std_vector<T> list(arena);`.
template <class T>
using arena_std_vector = std::vector<T, arena_allocator<T>>;
#endif

} // namespace vtr::alloc
