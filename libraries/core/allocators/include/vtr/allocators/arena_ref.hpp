// Arenas lent per request or response (arena_allocator, arena_ref, arena_source,
// owned_arena, block_arenas, arena_handle), for libraries that let their caller choose the
// memory. Part of arena.hpp, which includes it at its end; included first, it includes
// arena.hpp.
//
// A protocol library that allocates for one message (a request head's fields, a
// response's, a handler's decoded parameters) takes the memory from an arena its caller
// chooses, so the caller decides how long what it holds lives. The library names no arena
// type: it takes any arena_allocator (through arena_ref where it is not a template), and a
// server takes an arena_source, which lends one arena per request.
//
// Every handle here allocates typed (arena_operations, arena.hpp) and marks and rewinds (decision
// 0100 item 5): mark() records the arena's position and rewind(mark) frees what was allocated after
// it, so a router drops a rejected route's decoding. An arena that cannot rewind (chunk_bump<>,
// whose chunks other threads may share) gives a mark that rewinds nothing: rewind() returns false
// and keeps everything. A mark is valid until the arena is rewound to an earlier one or given back;
// rewinding to a later mark than the arena's position is a contract violation (span_arena panics).
// Nothing made after a mark may be used after a rewind to it.
#pragma once

#include <cstring>
#include <vtr/allocators/arena.hpp> // IWYU pragma: keep

namespace vtr::alloc {

// An arena: allocate(n, align) hands out memory, nullptr when it is full, and nothing is
// given back block by block; the owner frees it all at once (reset, rewind, destructor or
// giving it back to its source). `align` is a power of two. span_arena and chunk_bump<>
// are arenas.
template <class A>
concept arena_allocator = allocation_source<A>;

// A position in an arena, from a handle's mark(), to rewind to. `rewindable` is false when
// the arena cannot rewind (or the handle held none): rewinding to it does nothing.
struct arena_mark {
  std::size_t position = 0;
  bool rewindable = false;
};

// Not `detail`: pool.hpp's detail is in an inline namespace, and a second one here would
// make vtr::alloc::detail ambiguous.
namespace arena_detail {
// An arena with mark() and rewind() of its own (span_arena), whose mark fits a size_t.
template <class A>
concept rewinds_natively =
    requires(A& a, const A& c) {
      { c.mark() } noexcept;
      { a.rewind(c.mark()) } noexcept;
    } && std::is_trivially_copyable_v<decltype(std::declval<const A&>().mark())> &&
    sizeof(decltype(std::declval<const A&>().mark())) <= sizeof(std::size_t);
// A handle that already speaks arena_mark (owned_arena, arena_ref, arena_handle).
template <class A>
concept rewinds_by_mark = requires(A& a, arena_mark m) {
  { a.mark() } noexcept -> std::same_as<arena_mark>;
  { a.rewind(m) } noexcept -> std::same_as<bool>;
};

template <class A>
arena_mark mark_of(A& arena) noexcept {
  if constexpr (rewinds_by_mark<A>) {
    return arena.mark();
  } else if constexpr (rewinds_natively<A>) {
    const auto m = arena.mark();
    arena_mark out{0, true};
    std::memcpy(&out.position, &m, sizeof m);
    return out;
  } else {
    (void)arena;
    return {};
  }
}
template <class A>
bool rewind_to(A& arena, arena_mark to) noexcept {
  if constexpr (rewinds_by_mark<A>) {
    return arena.rewind(to);
  } else if constexpr (rewinds_natively<A>) {
    if (!to.rewindable)
      return false;
    decltype(arena.mark()) m;
    std::memcpy(&m, &to.position, sizeof m);
    arena.rewind(m);
    return true;
  } else {
    (void)arena;
    (void)to;
    return false;
  }
}
} // namespace arena_detail

// Any arena by reference, type-erased: what code that is not a template allocates through.
// The arena must outlive every arena_ref to it. A default-constructed one refers to no
// arena: its allocate() returns nullptr and its marks rewind nothing.
class arena_ref : public arena_operations {
  struct ops {
    void* (*allocate)(void* arena, std::size_t n, std::size_t align) noexcept;
    arena_mark (*mark)(void* arena) noexcept;
    bool (*rewind)(void* arena, arena_mark to) noexcept;
  };
  template <class A>
  static constexpr ops ops_for{
      [](void* a, std::size_t n, std::size_t align) noexcept -> void* {
        return static_cast<A*>(a)->allocate(n, align);
      },
      [](void* a) noexcept { return arena_detail::mark_of(*static_cast<A*>(a)); },
      [](void* a, arena_mark to) noexcept {
        return arena_detail::rewind_to(*static_cast<A*>(a), to);
      }};
  static constexpr ops none{
      [](void*, std::size_t, std::size_t) noexcept -> void* { return nullptr; },
      [](void*) noexcept { return arena_mark{}; },
      [](void*, arena_mark) noexcept { return false; }};

public:
  constexpr arena_ref() noexcept : arena_(nullptr), ops_(&none) {}
  template <arena_allocator A>
    requires(!std::same_as<std::remove_cv_t<A>, arena_ref>)
  constexpr arena_ref(A& arena) noexcept // NOLINT(google-explicit-constructor): an argument
      : arena_(&arena), ops_(&ops_for<A>) {}

  // `bytes` bytes aligned to `align` (a power of two) from the arena, or nullptr when it is
  // full.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) const noexcept {
    return ops_->allocate(arena_, bytes, align);
  }
  // The arena's position now (see the header comment).
  [[nodiscard]] arena_mark mark() const noexcept { return ops_->mark(arena_); }
  // Frees what was allocated after `to`; false (and nothing freed) when the arena cannot
  // rewind.
  bool rewind(arena_mark to) const noexcept { return ops_->rewind(arena_, to); }
  // Whether this refers to `arena`.
  [[nodiscard]] bool refers_to(const void* arena) const noexcept { return arena_ == arena; }

private:
  void* arena_;
  const ops* ops_;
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
// (default constructed, moved from or released) it holds nothing, allocate() returns
// nullptr and its marks rewind nothing. The source must outlive it.
class owned_arena : public arena_operations {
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
  // The held arena's position (one that rewinds nothing when none is held).
  [[nodiscard]] arena_mark mark() const noexcept {
    return arena_ ? ops_->mark(arena_) : arena_mark{};
  }
  // Frees what the held arena allocated after `to`; false when none is held or it cannot
  // rewind.
  bool rewind(arena_mark to) noexcept { return arena_ ? ops_->rewind(arena_, to) : false; }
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
    arena_mark (*mark)(void* arena) noexcept;
    bool (*rewind)(void* arena, arena_mark to) noexcept;
  };
  template <arena_source S>
  static constexpr ops ops_for{
      [](void* a, std::size_t n, std::size_t align) noexcept -> void* {
        return static_cast<typename S::arena_type*>(a)->allocate(n, align);
      },
      [](void* s, void* a) noexcept {
        static_cast<S*>(s)->release(static_cast<typename S::arena_type*>(a));
      },
      [](void* a) noexcept {
        return arena_detail::mark_of(*static_cast<typename S::arena_type*>(a));
      },
      [](void* a, arena_mark to) noexcept {
        return arena_detail::rewind_to(*static_cast<typename S::arena_type*>(a), to);
      }};
  void* arena_ = nullptr;
  void* source_ = nullptr;
  const ops* ops_ = nullptr;
};

// An arena as an object of its own, for code that binds the arena by reference (decision
// 0100 item 8: `web::arena` is this): neither copied nor moved, so a reference to it stays
// valid where it was made, the router's frame for a request. It refers to the arena behind
// `ref`, which must outlive it, and allocates, marks and rewinds as arena_ref does.
class arena_handle : public arena_operations {
public:
  explicit arena_handle(arena_ref ref) noexcept : ref_(ref) {}
  arena_handle(const arena_handle&) = delete;
  arena_handle& operator=(const arena_handle&) = delete;

  // `bytes` bytes aligned to `align` (a power of two), or nullptr when the arena is full.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) const noexcept {
    return ref_.allocate(bytes, align);
  }
  [[nodiscard]] arena_mark mark() const noexcept { return ref_.mark(); }
  // As arena_ref::rewind.
  bool rewind(arena_mark to) const noexcept { return ref_.rewind(to); }
  // The arena, for code that takes an arena_ref.
  [[nodiscard]] arena_ref ref() const noexcept { return ref_; }

private:
  arena_ref ref_;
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
