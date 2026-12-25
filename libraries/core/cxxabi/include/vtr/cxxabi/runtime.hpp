// The state of C++ exceptions on one core (decision 0096 item 2): the record the runtime
// keeps before each thrown object, where the records come from, the list of caught
// exceptions, and the operations `__cxa_*` perform on them (Itanium C++ ABI, section 2.4,
// "Throwing an Exception", and 2.5, "Catching an Exception"; the dependent exceptions of
// `std::rethrow_exception`, as GCC and Clang's runtimes keep them).
//
// Portable and testable on any host: the operations take a `core_state` and return what
// the caller must do (panic, terminate, raise), so src/abi.cpp is the only code that
// calls the unwinder, `std::terminate` or the panic, and the host tests drive every path.
// No TLS and no atomics: each core has its own state, which only that core touches (a
// throw cannot suspend and a handler cannot `co_await`, so nothing in flight moves
// between cores); an `exception_ptr` never crosses a core, and `add_ref` and `release`
// refuse one that does (R6). So the core that threw an exception gives its memory back.
//
// Memory (decision 0257 item 18): one exception at a time lies in a slot of the core, which
// costs no call. Each further one, and one larger than a slot, comes from the program's
// memory through `vtr_exception_take`. The other slots are for a throw when that has none
// left, a `bad_alloc` before all. Only an exception that finds neither is refused (the ABI
// layer panics). Caught exceptions are linked through their records, to any depth.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vtr/unwind/raise.hpp>

extern "C" {
// `bytes` for an exception, aligned to 16; null at once when there are none. Never called
// from an interrupt handler (which must not throw), nor while the program's heap works on a
// request: a heap answers first, and its caller throws. An image's platform defines both
// over its page heap; without that they answer null, and exceptions have the slots alone. A
// hosted build of this library, which only its tests use, takes from `operator new`.
void* vtr_exception_take(std::size_t bytes) noexcept;
// Gives back what `vtr_exception_take(bytes)` answered, on the core that took it.
void vtr_exception_give(void* memory, std::size_t bytes) noexcept;
}

namespace vtr::cxxabi {

inline constexpr std::size_t slots_per_core = 4;
// How many slots, the first ones, exceptions take before they ask for memory. The others
// wait for a throw that finds none.
inline constexpr std::size_t slots_before_memory = 1;
// The largest thrown object a slot holds, in bytes (vtr's kinds are at most 32: decision
// 0096 item 9).
inline constexpr std::size_t object_capacity = 64;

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
// throws. A foreign exception (another runtime's) has one while it is caught, for its place
// in the list; only its `adjusted` and `below` are used.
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
  record* below = nullptr;  // while caught: the exception caught before it
#if defined(VTR_UNWIND_EHABI)
  std::array<std::uint32_t, 3> padding{}; // so that `unwind`, 88 bytes here, ends the record
#endif
  std::size_t bytes = 0; // from vtr_exception_take, this record included; 0 in a slot
  unsigned core = 0;     // the core that holds it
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
class exception_pool {
public:
  static constexpr std::size_t capacity = slots_per_core;
  static constexpr std::size_t slot_bytes = sizeof(record) + object_capacity;

  // A free slot's record, zeroed but for `core`, among the `first` slots; null when all of
  // these are taken. The object's bytes are what the last one left.
  record* take(unsigned core, std::size_t first = capacity) noexcept;
  // Puts back the slot `entry` came from. `entry` must be this pool's.
  void put(record* entry) noexcept;
  // The live entry's slot, or capacity when it is not owned by this pool.
  [[nodiscard]] std::size_t index(const record* entry) const noexcept;
  [[nodiscard]] std::size_t in_use() const noexcept;

private:
  alignas(16) std::array<std::array<std::byte, slot_bytes>, capacity> slots_{};
  std::array<bool, capacity> used_{};
};

// The caught exceptions, innermost first (Itanium 2.5.2's caughtExceptions), linked through
// their records. A record is in it at most once: a rethrown exception caught again inside
// its own handler is still on top.
class caught_list {
public:
  void push(record* entry) noexcept;
  void pop() noexcept; // nothing when empty
  [[nodiscard]] record* top() const noexcept { return top_; }
  [[nodiscard]] std::size_t size() const noexcept; // counts them

private:
  record* top_ = nullptr;
};

// One core's exceptions. Constant-initialized: no static constructor runs.
struct core_state {
  unsigned core = 0;
  exception_pool pool;
  caught_list caught;
  unsigned uncaught = 0;    // thrown and not yet caught (std::uncaught_exceptions)
  unsigned from_memory = 0; // live records that lie in no slot
  // The foreign exception on top of `caught` that its handler rethrew: the handler's
  // end takes it off the list without deleting it (set by prepare_rethrow, cleared by
  // end_catch).
  unwind::exception_header* rethrown_foreign = nullptr;

  // The records that live, wherever they lie.
  [[nodiscard]] std::size_t live() const noexcept { return pool.in_use() + from_memory; }
};

// ---- The operations (the ABI layer's bodies). Each runs on the core `state` is for.

// __cxa_allocate_exception: storage for an object of `size` bytes, aligned to 16, after a
// zeroed record; null when neither the program's memory nor a slot has room for it.
void* allocate_exception(core_state& state, std::size_t size) noexcept;
// __cxa_free_exception: the storage back, the object not destroyed.
void free_exception(core_state& state, void* object) noexcept;
// __cxa_init_primary_exception: the record of a primary exception with no references.
record* init_primary(void* object, const void* type, destructor destroy) noexcept;
// A dependent record throwing `primary`, which gains a reference, ready to raise with
// `cleanup` as its unwind header's (std::rethrow_exception; counted uncaught); null when
// there is no room for it or `primary` is another core's (`primary` unchanged).
record* make_dependent(core_state& state, record* primary,
                       unwind::exception_cleanup cleanup) noexcept;

// What a reference count change asks of the caller.
enum class ref_outcome : std::uint8_t {
  done,
  wrong_core // the record belongs to another core (the caller panics)
};
// A reference to a primary record (an exception_ptr copied, a throw).
ref_outcome add_ref(core_state& state, record* primary) noexcept;
// One reference dropped; at none the object is destroyed and its storage given back.
ref_outcome release(core_state& state, record* primary) noexcept;
// A native exception that another runtime caught and is done with (its header's cleanup): a
// dependent's storage goes back, and one reference to its primary is dropped.
ref_outcome release_caught(core_state& state, record* entry) noexcept;

// __cxa_throw's first step: the record of `object` initialized, its one reference the
// throw, `cleanup` its unwind header's (what a foreign runtime that catches it deletes it
// through), counted uncaught; the header to raise.
unwind::exception_header* prepare_throw(core_state& state, void* object, const void* type,
                                        destructor destroy,
                                        unwind::exception_cleanup cleanup) noexcept;

// __cxa_begin_catch: the exception goes on the caught list (unless it is on top already)
// and the handler's object is returned (null for a thrown null pointer, which a pointer
// handler receives as its value); nothing when a foreign exception finds no room for its
// record (the caller panics).
std::optional<void*> begin_catch(core_state& state, unwind::exception_header* header) noexcept;
// __cxa_end_catch: the innermost handler ends. A native exception's last handler drops
// its reference (a dependent's storage goes back and its primary is released); a foreign one
// is deleted through its cleanup. Nothing happens with nothing caught.
void end_catch(core_state& state) noexcept;
// __cxa_rethrow's first step: the header to raise again (marked rethrown, counted
// uncaught), or null with nothing caught (the caller terminates).
unwind::exception_header* prepare_rethrow(core_state& state) noexcept;
// The innermost caught exception's header, null with nothing caught.
unwind::exception_header* innermost(const core_state& state) noexcept;
// std::current_exception: the primary record of the innermost caught native exception,
// or null (none caught, or a foreign one).
record* current(const core_state& state) noexcept;

} // namespace vtr::cxxabi
