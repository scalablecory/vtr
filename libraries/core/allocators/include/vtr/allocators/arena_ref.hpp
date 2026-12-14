// Arenas lent per request or response (arena_allocator, arena_ref, arena_source,
// owned_arena, block_arenas), for libraries that let their caller choose the memory.
// Part of arena.hpp, which includes it at its end; included first, it includes arena.hpp.
//
// A protocol library that allocates for one message (a request head's fields, a
// response's, a handler's decoded parameters) takes the memory from an arena its caller
// chooses, so the caller decides how long what it holds lives. The library names no arena
// type: it takes any arena_allocator (through arena_ref where it is not a template), and a
// server takes an arena_source, which lends one arena per request.
#pragma once

#include <vtr/allocators/arena.hpp> // IWYU pragma: keep

namespace vtr::alloc {

// An arena: allocate(n, align) hands out memory, nullptr when it is full, and nothing is
// given back block by block; the owner frees it all at once (reset, rewind, destructor or
// giving it back to its source). `align` is a power of two. span_arena and arena<> are
// arenas.
template <class A>
concept arena_allocator = allocation_source<A>;

// Any arena by reference, type-erased: what code that is not a template allocates through.
// The arena must outlive every arena_ref to it. A default-constructed one refers to no
// arena: its allocate() returns nullptr.
class arena_ref {
public:
  constexpr arena_ref() noexcept
      : arena_(nullptr),
        allocate_([](void*, std::size_t, std::size_t) noexcept -> void* { return nullptr; }) {}
  template <arena_allocator A>
    requires(!std::same_as<std::remove_cv_t<A>, arena_ref>)
  constexpr arena_ref(A& arena) noexcept // NOLINT(google-explicit-constructor): an argument
      : arena_(&arena), allocate_([](void* x, std::size_t n, std::size_t align) noexcept -> void* {
          return static_cast<A*>(x)->allocate(n, align);
        }) {}

  // `bytes` bytes aligned to `align` (a power of two) from the arena, or nullptr when it is
  // full.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) const noexcept {
    return allocate_(arena_, bytes, align);
  }
  // Whether this refers to `arena`.
  [[nodiscard]] bool refers_to(const void* arena) const noexcept { return arena_ == arena; }

private:
  void* arena_;
  void* (*allocate_)(void*, std::size_t, std::size_t) noexcept;
};

// Lends arenas, one per request (or response): acquire() returns an arena of type
// arena_type, nullptr when none is available; release() takes one back, and with it all
// that was allocated from it. An arena is used by one owner at a time; the source must
// outlive every arena it lent.
template <class S>
concept arena_source =
    arena_allocator<typename S::arena_type> && requires(S& s, typename S::arena_type* a) {
      { s.acquire() } noexcept -> std::same_as<typename S::arena_type*>;
      { s.release(a) } noexcept -> std::same_as<void>;
    };

// An arena lent by an arena_source, given back when this is destroyed or release()d.
// Move-only, and type-erased so that a class that is not a template can hold one; empty
// (default constructed, moved from or released) it holds nothing and allocate() returns
// nullptr. The source must outlive it.
class owned_arena {
public:
  owned_arena() noexcept = default;
  // Holds `arena`, which `source` lent (nullptr: empty).
  template <arena_source S>
  owned_arena(S& source, typename S::arena_type* arena) noexcept
      : arena_(arena), source_(&source), ops_(&ops_for<S>) {}
  owned_arena(owned_arena&& other) noexcept
      : arena_(other.arena_), source_(other.source_), ops_(other.ops_) {
    other.arena_ = nullptr;
  }
  owned_arena& operator=(owned_arena&& other) noexcept {
    if (this != &other) {
      release();
      arena_ = other.arena_;
      source_ = other.source_;
      ops_ = other.ops_;
      other.arena_ = nullptr;
    }
    return *this;
  }
  owned_arena(const owned_arena&) = delete;
  owned_arena& operator=(const owned_arena&) = delete;
  ~owned_arena() { release(); }

  explicit operator bool() const noexcept { return arena_ != nullptr; }
  // From the held arena; nullptr when it is full or nothing is held.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return arena_ ? ops_->allocate(arena_, bytes, align) : nullptr;
  }
  // Gives the arena back to its source now; empty afterwards.
  void release() noexcept {
    if (arena_)
      ops_->release(source_, arena_);
    arena_ = nullptr;
  }

private:
  struct ops {
    void* (*allocate)(void* arena, std::size_t n, std::size_t align) noexcept;
    void (*release)(void* source, void* arena) noexcept;
  };
  template <arena_source S>
  static constexpr ops ops_for{[](void* a, std::size_t n, std::size_t align) noexcept -> void* {
                                 return static_cast<typename S::arena_type*>(a)->allocate(n, align);
                               },
                               [](void* s, void* a) noexcept {
                                 static_cast<S*>(s)->release(
                                     static_cast<typename S::arena_type*>(a));
                               }};
  void* arena_ = nullptr;
  void* source_ = nullptr;
  const ops* ops_ = nullptr;
};

// An arena_source of span arenas of `bytes` bytes each, every one a block of its own from
// allocator `A` (the span_arena at the block's start, its region behind it). acquire()
// returns nullptr when `A` is out of memory.
template <allocator A>
class block_arenas {
  static constexpr std::size_t header = align_up(sizeof(span_arena), alignment);

public:
  using arena_type = span_arena;
  explicit block_arenas(std::size_t bytes, A blocks = {}) noexcept : a_(blocks), bytes_(bytes) {}

  [[nodiscard]] span_arena* acquire() noexcept {
    void* p = a_.allocate(header + bytes_, alignment);
    if (p == nullptr)
      return nullptr;
    return ::new (p) span_arena({static_cast<std::byte*>(p) + header, bytes_});
  }
  void release(span_arena* arena) noexcept {
    arena->~span_arena();
    a_.deallocate(arena, header + bytes_, alignment);
  }
  // The bytes each arena holds.
  [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }

private:
  [[no_unique_address]] A a_;
  std::size_t bytes_;
};

} // namespace vtr::alloc
