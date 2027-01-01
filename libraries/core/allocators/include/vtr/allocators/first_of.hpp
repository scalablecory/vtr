// Two allocators of the family (allocator.hpp) as one: a block comes from the first while
// that has room, and else from the second.
//
//   vtr::alloc::free_list_heap fast_heap(fast_memory);
//   using fast_first = alloc::first_of<alloc::global<fast_heap>, alloc::default_pool>;
//   using sound = std::vector<float, alloc::std_allocator<float, fast_first>>;
//
// Which of the two served a block is what the first one's owns() says:
// `fast_heap.owns(samples.data())`. Each deallocate asks it too, to give the block back
// where it came from: with free_list_heap two comparisons of an address, and no lookup.
#pragma once

#include <concepts>
#include <cstddef>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>

namespace vtr::alloc {

// The allocator object `Object`, a variable with static storage, as an allocator without
// state: a container over it holds no pointer. Object has to live longer than each of them,
// and be constructed before the first of them allocates: define it above them, in the same
// source file, or `constinit`.
template <auto& Object>
  requires allocator<std::remove_reference_t<decltype(Object)>>
struct global {
  static constexpr bool can_refuse =
      vtr::alloc::can_refuse<std::remove_reference_t<decltype(Object)>>;
  static void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    return Object.allocate(bytes, align);
  }
  static void* try_allocate(std::size_t bytes, std::size_t align = natural) noexcept
    requires requires { Object.try_allocate(bytes, align); }
  {
    return Object.try_allocate(bytes, align);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align = natural) noexcept {
    Object.deallocate(block, bytes, align);
  }
  static bool owns(const void* block) noexcept
    requires requires { Object.owns(block); }
  {
    return Object.owns(block);
  }
};

// An allocator that says whether a block is one of its own, for an address of any other
// allocator too.
template <class A>
concept knows_its_own = allocator<A> && requires(const A& a, const void* block) {
  { a.owns(block) } noexcept -> std::same_as<bool>;
};

// An allocator that can say that it is full: by try_allocate, as free_list_heap, or by
// allocate itself, as one with a limit (allocator.hpp).
template <class A>
concept tells_when_full = can_refuse<A> || requires(A& a, std::size_t n) {
  { a.try_allocate(n, n) } noexcept -> std::same_as<void*>;
};

namespace first_of_detail {
// A's block, or nullptr when it is full.
template <class A>
void* ask(A&& a, std::size_t bytes, std::size_t align) noexcept {
  if constexpr (requires { a.try_allocate(bytes, align); })
    return a.try_allocate(bytes, align);
  else
    return a.allocate(bytes, align);
}

// The two allocators of a first_of. Two without state are not kept at all: as empty members
// they would still make each container a pointer larger on Windows.
template <class First, class Second>
struct two_allocators {
  [[no_unique_address]] First one{};
  [[no_unique_address]] Second other{};
  First& first() noexcept { return one; }
  Second& second() noexcept { return other; }
  const First& first() const noexcept { return one; }
  const Second& second() const noexcept { return other; }
  friend constexpr bool operator==(const two_allocators&, const two_allocators&) noexcept = default;
};
template <class First, class Second>
  requires(is_stateless<First> && is_stateless<Second>)
struct two_allocators<First, Second> {
  constexpr two_allocators() noexcept = default;
  constexpr two_allocators(First, Second) noexcept {}
  static First first() noexcept { return {}; }
  static Second second() noexcept { return {}; }
  friend constexpr bool operator==(const two_allocators&, const two_allocators&) noexcept = default;
};
} // namespace first_of_detail

// First while it has room, then Second. Both are held by value: allocator_ref for one with
// state. What First has no room for, its size or alignment too, goes to Second, whose answer
// is the answer: without memory it ends the program, and with a limit it can refuse.
template <knows_its_own First, allocator Second>
  requires tells_when_full<First>
class first_of : first_of_detail::two_allocators<First, Second> {
  using both = first_of_detail::two_allocators<First, Second>;

public:
  static constexpr bool can_refuse = vtr::alloc::can_refuse<Second>;

  constexpr first_of() noexcept = default;
  constexpr first_of(First first, Second second) noexcept : both{first, second} {}

  void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    void* block = first_of_detail::ask(both::first(), bytes, align);
    return block ? block : both::second().allocate(bytes, align);
  }
  // nullptr when both are full, so that a first_of can be the First of another.
  void* try_allocate(std::size_t bytes, std::size_t align = natural) noexcept
    requires tells_when_full<Second>
  {
    void* block = first_of_detail::ask(both::first(), bytes, align);
    return block ? block : first_of_detail::ask(both::second(), bytes, align);
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align = natural) noexcept {
    if (both::first().owns(block))
      both::first().deallocate(block, bytes, align);
    else
      both::second().deallocate(block, bytes, align);
  }
  // Whether either has given out `block`, so that a first_of can be the First of another.
  bool owns(const void* block) const noexcept
    requires knows_its_own<Second>
  {
    return both::first().owns(block) || both::second().owns(block);
  }
  friend constexpr bool operator==(const first_of&, const first_of&) noexcept = default;
};

} // namespace vtr::alloc
