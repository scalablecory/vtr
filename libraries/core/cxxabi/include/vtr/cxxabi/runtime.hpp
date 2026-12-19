// The state of C++ exceptions on one core (decision 0096 item 2): the record the runtime
// keeps before each thrown object, the fixed pool the records come from, the stack of
// caught exceptions, and the operations `__cxa_*` perform on them (Itanium C++ ABI,
// section 2.4, "Throwing an Exception", and 2.5, "Catching an Exception"; the
// dependent exceptions of `std::rethrow_exception`, as GCC and Clang's runtimes keep
// them).
//
// Portable and testable on any host: the operations take a `core_state` and return what
// the caller must do (panic, terminate, raise), so src/abi.cpp is the only code that
// calls the unwinder, `std::terminate` or the panic, and the host tests drive every path.
// No TLS and no atomics: each core has its own state, which only that core touches (a
// throw cannot suspend and a handler cannot `co_await`, so nothing in flight moves
// between cores); an `exception_ptr` never crosses a core, and `add_ref` and `release`
// refuse one that does (R6).
//
// Exhaustion: a pool of `slots_per_core` records per core; an object larger than
// `object_capacity` or a full pool is refused (the ABI layer panics: decision 0096 item 2,
// R12), as is a caught stack deeper than `caught_depth`.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

#include <vtr/unwind/raise.hpp>

namespace vtr::cxxabi {

inline constexpr std::size_t slots_per_core = 4;
// The largest thrown object a slot holds, in bytes (vtr's kinds are at most 32: decision
// 0096 item 9).
inline constexpr std::size_t object_capacity = 64;
// Caught exceptions one core holds at once: every pool slot, plus foreign exceptions.
inline constexpr std::size_t caught_depth = 8;

// The exception classes of the records this runtime raises (Itanium C++ ABI, 2.2.1:
// "GNUCC++\0" for a primary exception; GCC and Clang mark a dependent one with a final
// "\x01"). The Itanium ABI's class is a 64-bit number, the first character its most
// significant byte; the Arm EHABI's is the eight characters in memory order (IHI 0038,
// 7.2), which a little-endian load reads the other way round.
#if defined(VTR_UNWIND_EHABI)
inline constexpr std::uint64_t primary_class = 0x002b2b4343554e47ULL;
inline constexpr std::uint64_t dependent_class = 0x012b2b4343554e47ULL;
#else
inline constexpr std::uint64_t primary_class = 0x474e5543432b2b00ULL;
inline constexpr std::uint64_t dependent_class = 0x474e5543432b2b01ULL;
#endif

using destructor = void (*)(void*);

// The runtime's record before a thrown object (the ABI's __cxa_refcounted_exception, laid
// out for this runtime only: compiled code sees only the object and `unwind`, which is
// last, so the object starts where the record ends). A dependent record (from
// `std::rethrow_exception`) has no object: `primary` names the record whose object it
// throws.
struct alignas(16) record {
  std::size_t references = 0;   // primary: the throw in flight and each exception_ptr
  const void* type = nullptr;   // primary: the thrown type's std::type_info
  destructor destroy = nullptr; // primary: the object's destructor, or null
  record* primary = nullptr;    // dependent: the record it throws; primary: null
  // Handlers holding it: positive while caught, negated by a rethrow until its handler
  // ends (Itanium 2.5.3, as GCC and Clang count it).
  int handlers = 0;
  // The search's findings for the cleanup pass's handler frame (Itanium 1.6.4, "the
  // personality routine may cache").
  int switch_value = 0;
  std::uintptr_t landing_pad = 0;
  void* adjusted = nullptr; // the object as the matching handler sees it
  unsigned core = 0;        // the core whose pool holds it
  unwind::exception_header unwind;
};
static_assert(sizeof(record) % 16 == 0, "the object after a record keeps 16-byte alignment");
// Clang's handler for a reference to a pointer (`catch (T*&)`) reads the object right after
// the unwind header, so no padding may follow it.
static_assert(offsetof(record, unwind) + sizeof(unwind::exception_header) == sizeof(record),
              "the unwind header ends where the object starts");

// The record before `object`, and the object after `entry`.
inline record* record_of(void* object) noexcept { return static_cast<record*>(object) - 1; }
inline void* object_of(record* entry) noexcept { return entry + 1; }
// The record whose unwind header is `header` (native exceptions only).
inline record* record_of(unwind::exception_header* header) noexcept {
  return reinterpret_cast<record*>(reinterpret_cast<std::byte*>(header) -
                                   offsetof(record, unwind)); // NOLINT
}
inline bool is_native(const unwind::exception_header* header) noexcept {
  return header->exception_class == primary_class || header->exception_class == dependent_class;
}
// The primary record a native one throws: itself, or a dependent's primary.
inline record* primary_of(record* entry) noexcept {
  return entry->primary != nullptr ? entry->primary : entry;
}

// The slots of one core: a record plus `object_capacity` bytes each.
template <std::size_t Capacity>
class basic_exception_pool {
public:
  static constexpr std::size_t capacity = Capacity;
  static constexpr std::size_t slot_bytes = sizeof(record) + object_capacity;

  // A free slot's record, zeroed but for `core`; null when every slot is taken.
  record* take(unsigned core) noexcept;
  // Puts back the slot `entry` came from. `entry` must be this pool's.
  void put(record* entry) noexcept;
  [[nodiscard]] bool owns(const record* entry) const noexcept;
  // The live entry's slot, or capacity when it is not owned by this pool.
  [[nodiscard]] std::size_t index(const record* entry) const noexcept;
  [[nodiscard]] std::size_t in_use() const noexcept;

protected:
  alignas(16) std::array<std::array<std::byte, slot_bytes>, Capacity> slots_{};
  std::array<bool, Capacity> used_{};
};

// The default pool keeps its concrete type and diagnostic sites. Its typed base owns
// exactly the same four slots; static composition adds no fields or indirection.
class exception_pool : public basic_exception_pool<slots_per_core> {
public:
  void put(record* entry) noexcept;
};

// The caught exceptions, innermost last (Itanium 2.5.2's caughtExceptions as an array:
// a foreign exception has no record to link through).
class caught_stack {
public:
  // False when the stack is full.
  [[nodiscard]] bool push(unwind::exception_header* header) noexcept;
  void pop() noexcept;
  [[nodiscard]] unwind::exception_header* top() const noexcept;
  [[nodiscard]] std::size_t size() const noexcept { return count_; }

private:
  std::array<unwind::exception_header*, caught_depth> entries_{};
  std::size_t count_ = 0;
};

// One core's exceptions. Constant-initialized: no static constructor runs.
template <std::size_t Capacity>
struct basic_core_state {
  unsigned core = 0;
  std::conditional_t<Capacity == slots_per_core, exception_pool, basic_exception_pool<Capacity>>
      pool;
  caught_stack caught;
  unsigned uncaught = 0; // thrown and not yet caught (std::uncaught_exceptions)
  // The foreign exception on top of `caught` that its handler rethrew: the handler's
  // end takes it off the stack without deleting it (set by prepare_rethrow, cleared by
  // end_catch).
  unwind::exception_header* rethrown_foreign = nullptr;
};

// The default concrete state preserves its public identity and adds no storage.
struct core_state : basic_core_state<slots_per_core> {};

// ---- The operations (the ABI layer's bodies). Each runs on the core `state` is for.
// Supplied for the concrete core_state and the explicit basic_core_state<5> test
// composition. Other owner types/capacities have no linked runtime implementation.

// __cxa_allocate_exception: the object's storage, after a zeroed record; null when
// `size` exceeds `object_capacity` or the pool is full.
template <class State>
void* allocate_exception(State& state, std::size_t size) noexcept;
// __cxa_free_exception: the slot back, the object not destroyed.
template <class State>
void free_exception(State& state, void* object) noexcept;
// __cxa_init_primary_exception: the record of a primary exception with no references.
record* init_primary(void* object, const void* type, destructor destroy) noexcept;
// A dependent record throwing `primary`, which gains a reference, ready to raise with
// `cleanup` as its unwind header's (std::rethrow_exception; counted uncaught); null when
// the pool is full or `primary` is another core's (`primary` unchanged).
template <class State>
record* make_dependent(State& state, record* primary, unwind::exception_cleanup cleanup) noexcept;

// What a reference count change asks of the caller.
enum class ref_outcome : std::uint8_t {
  done,
  wrong_core // the record belongs to another core's pool (the caller panics)
};
// A reference to a primary record (an exception_ptr copied, a throw).
template <class State>
ref_outcome add_ref(State& state, record* primary) noexcept;
// Default release retains its original out-of-line diagnostic site.
ref_outcome release(core_state& state, record* primary) noexcept;
// One reference dropped; at none the object is destroyed and its slot freed.
template <class State>
ref_outcome release(State& state, record* primary) noexcept;

// __cxa_throw's first step: the record of `object` initialized, its one reference the
// throw, `cleanup` its unwind header's (what a foreign runtime that catches it deletes it
// through), counted uncaught; the header to raise.
template <class State>
unwind::exception_header* prepare_throw(State& state, void* object, const void* type,
                                        destructor destroy,
                                        unwind::exception_cleanup cleanup) noexcept;

// __cxa_begin_catch: the exception goes on the caught stack (unless it is on top already)
// and the handler's object is returned (null for a thrown null pointer, which a pointer
// handler receives as its value); nothing when the stack is full (the caller panics).
template <class State>
std::optional<void*> begin_catch(State& state, unwind::exception_header* header) noexcept;
// __cxa_end_catch: the innermost handler ends. A native exception's last handler drops
// its reference (a dependent's slot is freed and its primary released); a foreign one is
// deleted through its cleanup. Nothing happens with nothing caught.
template <class State>
void end_catch(State& state) noexcept;
// __cxa_rethrow's first step: the header to raise again (marked rethrown, counted
// uncaught), or null with nothing caught (the caller terminates).
template <class State>
unwind::exception_header* prepare_rethrow(State& state) noexcept;
// std::current_exception: the primary record of the innermost caught native exception,
// or null (none caught, or a foreign one).
template <class State>
record* current(const State& state) noexcept;

} // namespace vtr::cxxabi
