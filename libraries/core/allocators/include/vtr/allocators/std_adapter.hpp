// Adapters between the allocator family (decision 0040) and the standard library's
// allocator models, both ways.
//
//   std_allocator<T, A>        an allocator of the family as a standard Allocator (for
//                              std::vector<T, std_allocator<T, A>> and the like); asks
//                              for alignof(T)
//   memory_resource_adapter<A> an allocator of the family as a std::pmr::memory_resource
//                              (hosted: <memory_resource> is not freestanding); passes
//                              pmr's alignment through
//   from_std<Alloc>            a standard Allocator as an allocator of the family
//   from_pmr                   a std::pmr::memory_resource as an allocator of the family
//
// A standard Allocator aligns only to its value type, so from_std serves alignments above
// 16 by over-allocating by the alignment and storing the original pointer in the word
// before the aligned one; the size given back on deallocation is the same arithmetic.
// std::allocator itself is asked for the exact size and alignment (aligned operator new,
// hosted), with no over-allocation.
// Running out: from_std and from_pmr return nullptr, whatever the Allocator or resource
// throws; std_allocator and memory_resource_adapter, which have no such answer, panic.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/panic.hpp>
#if __STDC_HOSTED__
#include <memory_resource>
#endif

namespace vtr::alloc {

// A is stored by value: a stateless A is default constructed; a stateful allocator is
// passed as allocator_ref<A> (a non-copyable one does not compile as A itself, a copyable
// one would be copied), and the referenced allocator must outlive every container using it.
template <class T, allocator A = default_pool>
class std_allocator {
public:
  using value_type = T;
  using is_always_equal = std::bool_constant<is_stateless<A>>;
  using propagate_on_container_copy_assignment = std::true_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;
  template <class U>
  struct rebind {
    using other = std_allocator<U, A>;
  };

  constexpr std_allocator() noexcept
    requires std::is_default_constructible_v<A>
  = default;
  constexpr explicit std_allocator(A a) noexcept : a_(a) {}
  template <class U>
  constexpr std_allocator(
      const std_allocator<U, A>& o) noexcept // NOLINT(google-explicit-constructor)
      : a_(o.underlying()) {}

  T* allocate(std::size_t n) {
    if (n > SIZE_MAX / 4 / sizeof(T))
      vtr::panic("std_allocator: size overflow");
    void* p = a_.allocate(n * sizeof(T), alignof(T));
    if (!p)
      vtr::panic("std_allocator: out of memory");
    return static_cast<T*>(p);
  }
  void deallocate(T* p, std::size_t n) noexcept { a_.deallocate(p, n * sizeof(T), alignof(T)); }

  [[nodiscard]] const A& underlying() const noexcept { return a_; }
  template <class U>
  friend bool operator==(const std_allocator& x, const std_allocator<U, A>& y) noexcept {
    if constexpr (is_stateless<A>)
      return true;
    else
      return x.underlying() == y.underlying();
  }

private:
  [[no_unique_address]] A a_{};
};

// A standard Allocator (of any value type; rebound to 16-byte units) as an allocator of
// the family. What its allocate throws is a refusal: nullptr.
template <class Alloc>
class from_std {
  struct alignas(alignment) unit {
    std::byte b[alignment];
  };
  using units = typename std::allocator_traits<Alloc>::template rebind_alloc<unit>;
  using traits = std::allocator_traits<units>;

public:
  explicit from_std(const Alloc& a = Alloc()) noexcept : a_(a) {}
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (!valid_alignment(align) || n > max_request || align > max_request)
      return nullptr;
    const std::size_t a = resolve_alignment(n, align);
#if __STDC_HOSTED__
    // std::allocator serves any alignment (aligned operator new, which is what it calls
    // for an over-aligned type): ask for exactly n bytes at a, nothing over (CA-9).
    if constexpr (is_std_allocator)
      return ::operator new(n == 0 ? 1 : n, std::align_val_t{a}, std::nothrow);
#endif
    if (a <= alignment)
      return take(count(n));
    auto* raw = reinterpret_cast<std::byte*>(take(count(n + a)));
    if (!raw)
      return nullptr;
    // raw is 16-byte aligned and a is at least 32, so there are at least 16 bytes before
    // the aligned address: room for the original pointer.
    auto* p = reinterpret_cast<std::byte*>(align_up(reinterpret_cast<std::uintptr_t>(raw) + 1, a));
    std::memcpy(p - sizeof raw, &raw, sizeof raw);
    return p;
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    if (!p)
      return;
    const std::size_t a = resolve_alignment(n, align);
#if __STDC_HOSTED__
    if constexpr (is_std_allocator)
      return ::operator delete(p, n == 0 ? 1 : n, std::align_val_t{a});
#endif
    if (a <= alignment)
      return traits::deallocate(a_, static_cast<unit*>(p), count(n));
    std::byte* raw;
    std::memcpy(&raw, static_cast<std::byte*>(p) - sizeof raw, sizeof raw);
    traits::deallocate(a_, reinterpret_cast<unit*>(raw), count(n + a));
  }

private:
  template <class>
  static constexpr bool std_allocator_v = false;
  template <class T>
  static constexpr bool std_allocator_v<std::allocator<T>> = true;
  static constexpr bool is_std_allocator = std_allocator_v<Alloc>;

  static std::size_t count(std::size_t n) noexcept { return n == 0 ? 1 : (n - 1) / alignment + 1; }
  unit* take(std::size_t n) noexcept {
    try {
      return traits::allocate(a_, n);
    } catch (...) {
      return nullptr;
    }
  }
  [[no_unique_address]] units a_;
};

#if __STDC_HOSTED__
// An allocator of the family as a pmr memory resource. A is stored by value: a stateless
// A needs no argument; a stateful allocator is passed as allocator_ref<A>.
template <allocator A = default_pool>
class memory_resource_adapter final : public std::pmr::memory_resource {
public:
  memory_resource_adapter() noexcept
    requires std::is_default_constructible_v<A>
  = default;
  explicit memory_resource_adapter(A a) noexcept : a_(a) {}

private:
  void* do_allocate(std::size_t bytes, std::size_t align) override {
    void* p = a_.allocate(bytes, align);
    if (!p)
      vtr::panic("memory_resource_adapter: out of memory");
    return p;
  }
  void do_deallocate(void* p, std::size_t bytes, std::size_t align) override {
    a_.deallocate(p, bytes, align);
  }
  // Equal only to itself: telling another adapter of the same stateless allocator apart
  // from any other resource needs RTTI, which freestanding profiles do not have. pmr
  // asks only to decide whether a container's move must copy, so this is safe.
  [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& o) const noexcept override {
    return this == &o;
  }

  [[no_unique_address]] A a_{};
};

// A pmr memory resource as an allocator of the family. What the resource throws from its
// allocate is a refusal: nullptr.
class from_pmr {
public:
  explicit from_pmr(std::pmr::memory_resource* r = std::pmr::get_default_resource()) noexcept
      : r_(r) {}
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (!valid_alignment(align))
      return nullptr;
    try {
      return r_->allocate(n == 0 ? 1 : n, resolve_alignment(n, align));
    } catch (...) {
      return nullptr;
    }
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    if (p)
      r_->deallocate(p, n == 0 ? 1 : n, resolve_alignment(n, align));
  }
  [[nodiscard]] std::pmr::memory_resource* resource() const noexcept { return r_; }
  friend bool operator==(const from_pmr&, const from_pmr&) noexcept = default;

private:
  std::pmr::memory_resource* r_;
};
static_assert(allocator<from_pmr>);
#endif

} // namespace vtr::alloc
