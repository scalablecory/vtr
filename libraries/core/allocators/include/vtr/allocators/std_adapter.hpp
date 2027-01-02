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
// Running out of memory ends the program here too: where a family allocator is below, in it;
// for from_std and from_pmr, when the Allocator or resource throws, whatever it throws.
// A container over an allocator with a limit (limited.hpp) is the one that can be refused: it
// throws out_of_space (no_space) from any call that makes it larger, and stays as it was.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>
#if __STDC_HOSTED__
#include <memory_resource>
#endif

namespace vtr::alloc {

namespace adapter_detail {
// `bytes` bytes from `a`. Throws: out_of_space when `a` has a limit and it is reached.
template <class A>
void* take(A&& a, std::size_t bytes,
           std::size_t align) noexcept(!can_refuse<std::remove_cvref_t<A>>) {
  void* const block = a.allocate(bytes, align);
  if constexpr (can_refuse<std::remove_cvref_t<A>>)
    if (block == nullptr)
      raise<out_of_space>(errc::no_space);
  return block;
}

// An adapter's allocator, as its base: one without state is not kept, since even an empty
// member makes each container a pointer larger on Windows.
template <class A>
class kept {
public:
  constexpr kept() noexcept = default;
  constexpr explicit kept(A a) noexcept : a_(a) {}
  constexpr A& get() noexcept { return a_; }
  constexpr const A& get() const noexcept { return a_; }

private:
  A a_{};
};
template <class A>
  requires is_stateless<A>
class kept<A> {
public:
  constexpr kept() noexcept = default;
  constexpr explicit kept(const A&) noexcept {}
  static constexpr A get() noexcept { return A{}; }
};
} // namespace adapter_detail

// A is stored by value: a stateless A is default constructed; a stateful allocator is
// passed as allocator_ref<A> (a non-copyable one does not compile as A itself, a copyable
// one would be copied), and the referenced allocator must outlive every container using it.
template <class T, allocator A = default_pool>
class std_allocator : adapter_detail::kept<A> {
  using memory = adapter_detail::kept<A>;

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
  constexpr explicit std_allocator(A a) noexcept : memory(a) {}
  template <class U>
  constexpr std_allocator(
      const std_allocator<U, A>& o) noexcept // NOLINT(google-explicit-constructor)
      : memory(o.underlying()) {}

  // Throws: out_of_space (no_space) when A has a limit and it is reached; nothing else.
  T* allocate(std::size_t n) noexcept(!can_refuse<A>) {
    if (n > max_request / sizeof(T))
      out_of_memory("std_allocator", SIZE_MAX);
    return static_cast<T*>(adapter_detail::take(memory::get(), n * sizeof(T), alignof(T)));
  }
  void deallocate(T* p, std::size_t n) noexcept {
    memory::get().deallocate(p, n * sizeof(T), alignof(T));
  }

  // The allocator it was made with; a stateless one by value.
  [[nodiscard]] constexpr decltype(auto) underlying() const noexcept { return memory::get(); }
  template <class U>
  friend bool operator==(const std_allocator& x, const std_allocator<U, A>& y) noexcept {
    if constexpr (is_stateless<A>)
      return true;
    else
      return x.underlying() == y.underlying();
  }
};

// A standard Allocator (of any value type; rebound to 16-byte units) as an allocator of
// the family. Its allocate throws when it has no memory, and the program ends.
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
    VTR_ASSERT(valid_alignment(align));
    if (n > max_request || align > max_request)
      out_of_memory("from_std", n > align ? n : align);
    const std::size_t a = resolve_alignment(n, align);
#if __STDC_HOSTED__
    // std::allocator serves any alignment (aligned operator new, which is what it calls
    // for an over-aligned type): ask for exactly n bytes at a, nothing over (CA-9).
    if constexpr (is_std_allocator) {
      void* const block = ::operator new(n == 0 ? 1 : n, std::align_val_t{a}, std::nothrow);
      if (block == nullptr)
        out_of_memory("from_std", n);
      return block;
    }
#endif
    if (a <= alignment)
      return take(count(n));
    auto* raw = reinterpret_cast<std::byte*>(take(count(n + a)));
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
      out_of_memory("from_std", n * sizeof(unit));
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
    return adapter_detail::take(a_, bytes, align);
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

// A pmr memory resource as an allocator of the family. The resource's allocate throws when it
// has no memory, and the program ends.
class from_pmr {
public:
  explicit from_pmr(std::pmr::memory_resource* r = std::pmr::get_default_resource()) noexcept
      : r_(r) {}
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    VTR_ASSERT(valid_alignment(align));
    try {
      return r_->allocate(n == 0 ? 1 : n, resolve_alignment(n, align));
    } catch (...) {
      out_of_memory("from_pmr", n);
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
