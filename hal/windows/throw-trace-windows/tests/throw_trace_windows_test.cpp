// throw-trace's capture on Windows, where it differs from the others: records follow the
// copies that the runtime makes of an exception, and go when one ends in any way, seen by the
// runtime or not. What a record holds is throw_trace_test's, which runs here too.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/microsoft_abi.hpp>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/throw_trace/windows.hpp>

#pragma clang diagnostic ignored "-Wlanguage-extension-token" // __try

namespace trace = vtr::throw_trace;
using trace::windows_runtime::records_in_use;

namespace {

struct plain_error : std::exception {};
[[gnu::noinline]] void throw_plain() { throw plain_error{}; }
void (*volatile throw_plain_fn)() = throw_plain;
// Another place that throws the same class.
[[gnu::noinline]] void throw_other() {
  asm volatile("nop"); // unlike throw_plain, so that the two stay two functions
  throw plain_error{};
}
void (*volatile throw_other_fn)() = throw_other;
[[gnu::noinline]] void rethrow(const std::exception_ptr& held) { std::rethrow_exception(held); }
void (*volatile rethrow_fn)(const std::exception_ptr&) = rethrow;

// Whether `pc` (a return address) lies in the bytes after `fn`'s entry.
bool within(std::uintptr_t pc, void (*fn)()) {
  const auto start = reinterpret_cast<std::uintptr_t>(fn);
  return pc > start && pc <= start + 256;
}
bool thrown_by(const std::exception& e, void (*fn)()) {
  const auto r = trace::find(e);
  return r && within(r->frames[0], fn);
}

template <class F>
std::exception_ptr held_from(F&& throws) {
  try {
    throws();
  } catch (...) {
    return std::current_exception();
  }
  return nullptr;
}

// What `lost` saw of an exception on its way.
struct sighting {
  const void* object = nullptr;
  bool traced = false;
};
const void* volatile lost_object;
volatile bool lost_traced;
CONTEXT lost_from;

// An SEH filter that goes back to `lost_from` instead of answering.
long leave(const EXCEPTION_POINTERS* raised) {
  const auto* const object =
      reinterpret_cast<const plain_error*>(raised->ExceptionRecord->ExceptionInformation[1]);
  lost_traced = trace::find(*object).has_value();
  lost_object = object;
  RtlRestoreContext(&lost_from, nullptr);
  return EXCEPTION_CONTINUE_SEARCH;
}

// Rethrows `held`, a plain_error, and leaves from an SEH filter straight for here, so that
// nothing unwinds the stack and the C++ runtime never ends the exception: what a handler
// outside this program's runtime comes to. No object here has a destructor, as __try
// requires.
[[gnu::noinline]] sighting lost(const std::exception_ptr& held) {
  lost_object = nullptr;
  RtlCaptureContext(&lost_from);
  if (lost_object != nullptr)
    return {lost_object, lost_traced};
  __try {
    // std::rethrow_exception without its copy of the pointer, which nothing would destroy.
    __ExceptionPtrRethrow(&held);
  } __except (leave(GetExceptionInformation())) {
  }
  return {};
}

// The same from `depth` calls further down the stack, each deeper by more than a throw takes.
[[gnu::noinline]] sighting lost_deep(const std::exception_ptr& held, int depth) {
  sighting (*volatile self)(const std::exception_ptr&, int) = lost_deep;
  volatile char room[4096];
  room[0] = 0;
  const sighting seen = depth != 0 ? self(held, depth - 1) : lost(held);
  room[1] = room[0];
  return seen;
}

// Waits for a thread that runs `body(argument)`.
struct thread {
  thread(LPTHREAD_START_ROUTINE body, void* argument)
      : handle(CreateThread(nullptr, 0, body, argument, 0, nullptr)) {}
  thread(thread&& other) noexcept : handle(std::exchange(other.handle, nullptr)) {}
  thread& operator=(thread&&) = delete;
  ~thread() {
    if (handle == nullptr)
      return;
    WaitForSingleObject(handle, INFINITE);
    CloseHandle(handle);
  }
  HANDLE handle;
};

} // namespace

TEST_CASE("throw-trace on Windows: a caught exception's record goes when its handler ends") {
  REQUIRE(records_in_use() == 0);
  try {
    throw_plain_fn();
  } catch (const std::exception&) {
    CHECK_EQ(records_in_use(), 1u);
  }
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: throw; keeps the exception's one record") {
  const std::uint32_t thrown = trace::counters().thrown;
  try {
    try {
      throw_plain_fn();
    } catch (const std::exception&) {
      void (*volatile again)() = [] { throw; };
      again();
    }
  } catch (const std::exception& e) {
    CHECK_EQ(records_in_use(), 1u);
    CHECK_EQ(trace::counters().dropped, 0u);
    CHECK_EQ(trace::counters().thrown, thrown + 1);
    CHECK(thrown_by(e, &throw_plain));
  }
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: each held copy has a record until its last holder lets go") {
  std::exception_ptr first = held_from(throw_plain_fn);
  std::exception_ptr second = held_from(throw_other_fn);
  CHECK_EQ(records_in_use(), 2u);
  std::exception_ptr shared = first;
  CHECK_EQ(records_in_use(), 2u);
  first = nullptr; // `shared` still holds it
  CHECK_EQ(records_in_use(), 2u);
  try {
    rethrow_fn(shared);
  } catch (const std::exception& e) {
    CHECK_EQ(records_in_use(), 3u);
    CHECK(thrown_by(e, &throw_plain));
  }
  CHECK_EQ(records_in_use(), 2u);
  shared = second; // the last holder of the first exception takes another
  CHECK_EQ(records_in_use(), 1u);
  shared = *&shared;
  CHECK_EQ(records_in_use(), 1u);
  try {
    rethrow_fn(shared);
  } catch (const std::exception& e) {
    CHECK(thrown_by(e, &throw_other));
  }
  second = nullptr;
  shared = nullptr;
  CHECK_EQ(records_in_use(), 0u);
}

namespace {
struct linked_error : std::exception {
  explicit linked_error(const std::exception_ptr& held) : next(held) {}
  std::exception_ptr next;
};
} // namespace

TEST_CASE("throw-trace on Windows: a pointer may take an exception that its own one owns") {
  std::exception_ptr outer =
      held_from([] { throw linked_error{held_from(throw_plain_fn)}; }); // the inner's only holder
  CHECK_EQ(records_in_use(), 2u);
  const std::byte* const record = trace::microsoft::record_of(&outer);
  REQUIRE(record != nullptr);
  const auto* const owner =
      reinterpret_cast<const linked_error*>(trace::microsoft::object_of(record));
  outer = owner->next;
  CHECK_EQ(records_in_use(), 1u);
  try {
    rethrow_fn(outer);
  } catch (const std::exception& e) {
    CHECK(thrown_by(e, &throw_plain));
  }
  outer = nullptr;
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: an exception that an SEH handler takes gives up its record") {
  const auto taken = [] {
    __try {
      throw_plain_fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      return GetExceptionCode();
    }
    return 0ul;
  };
  CHECK_EQ(taken(), trace::microsoft::cxx_exception);
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: exceptions that end unseen by the runtime do not fill the "
          "table") {
  std::exception_ptr held = held_from(throw_plain_fn);
  // From twice as many depths as there are records, each time above the last.
  for (int depth = 2 * static_cast<int>(trace::hosted_slots); depth >= 0; --depth)
    REQUIRE(lost_deep(held, depth).traced);
  CHECK_EQ(records_in_use(), 2u); // `held`'s and the last one's
  for (int i = 0; i < 1000; ++i)
    REQUIRE(lost_deep(held, 0).traced);
  CHECK_EQ(records_in_use(), 2u); // one address, one record
  CHECK_EQ(trace::counters().dropped, 0u);
  held = nullptr;
  CHECK_EQ(records_in_use(), 1u);
  try {
    throw_other_fn();
  } catch (const std::exception& e) {
    CHECK(thrown_by(e, &throw_other));
    CHECK_EQ(records_in_use(), 1u);
  }
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: an exception never thrown has no trace where one that ended "
          "unseen left a record") {
  const std::exception_ptr real = held_from(throw_plain_fn);
  const std::exception_ptr made = std::make_exception_ptr(plain_error{});
  const std::exception_ptr* const both[] = {&real, &made};
  sighting seen[2];
  for (int i = 0; i < 2; ++i) // one call, so that both objects are at one address
    seen[i] = lost(*both[i]);
  CHECK(seen[0].traced);
  CHECK(!seen[1].traced);
  CHECK(seen[0].object == seen[1].object); // or the case shows nothing
}

TEST_CASE("throw-trace on Windows: a thread that ends in a handler gives up its records") {
  {
    std::array<unsigned, 2> in_handler{};
    const thread ended(
        [](void* out) -> DWORD {
          try {
            throw_plain_fn();
          } catch (...) {
            static_cast<unsigned*>(out)[0] = static_cast<unsigned>(records_in_use());
            ExitThread(0);
          }
          return 0;
        },
        in_handler.data());
    WaitForSingleObject(ended.handle, INFINITE);
    CHECK_EQ(in_handler[0], 1u);
  }
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: a throw on one fiber leaves the record of another's") {
  void* const home = ConvertThreadToFiber(nullptr);
  REQUIRE(home != nullptr);
  static void* back;
  back = home;
  static bool found;
  found = false;
  void* const other = CreateFiber(
      0,
      [](void*) {
        try {
          throw_other_fn();
        } catch (const std::exception& e) {
          found = thrown_by(e, &throw_other);
        }
        SwitchToFiber(back);
      },
      nullptr);
  REQUIRE(other != nullptr);
  try {
    throw_plain_fn();
  } catch (const std::exception& e) {
    SwitchToFiber(other);
    CHECK(found);
    CHECK(thrown_by(e, &throw_plain));
  }
  DeleteFiber(other);
  ConvertFiberToThread();
  CHECK_EQ(records_in_use(), 0u);
}

namespace {
// Its copy throws and catches one of its own class first, once.
struct busy_copy : std::exception {
  static inline bool busy = false;
  static inline bool inner_traced = false;
  busy_copy() = default;
  busy_copy(const busy_copy& other) noexcept : std::exception(other) {
    if (!busy)
      return;
    busy = false;
    void (*volatile throws)() = [] { throw busy_copy{}; };
    try {
      try {
        throws();
      } catch (const busy_copy&) {
        throw;
      }
    } catch (const busy_copy& e) {
      inner_traced = trace::find(e).has_value();
    }
  }
  busy_copy& operator=(const busy_copy&) = delete;
};
[[gnu::noinline]] void throw_busy() { throw busy_copy{}; }
void (*volatile throw_busy_fn)() = throw_busy;
} // namespace

TEST_CASE("throw-trace on Windows: a copy that throws meanwhile does not take the trace of the "
          "exception being rethrown") {
  busy_copy::busy = false;
  const std::exception_ptr held = held_from(throw_busy_fn);
  busy_copy::busy = true;
  busy_copy::inner_traced = false;
  try {
    rethrow_fn(held);
  } catch (const std::exception& e) {
    CHECK(!busy_copy::busy);
    CHECK(busy_copy::inner_traced);
    CHECK(thrown_by(e, &throw_busy));
    CHECK_EQ(records_in_use(), 2u);
  }
  // And while the first copy is made.
  busy_copy::busy = true;
  std::exception_ptr again = held_from([&] {
    void (*volatile throws)() = throw_busy;
    throws();
  });
  CHECK(!busy_copy::busy);
  CHECK_EQ(records_in_use(), 2u);
  try {
    rethrow_fn(again);
  } catch (const std::exception& e) {
    CHECK(thrown_by(e, &throw_busy));
  }
}

TEST_CASE("throw-trace on Windows: an exception that ends on another thread frees its record, "
          "whichever holder is last") {
  static std::atomic<int> go;
  static std::exception_ptr shared[2];
  static std::atomic<bool> lost;
  lost = false;
  for (int round = 0; round < 500; ++round) {
    go = 0;
    shared[0] = held_from(throw_plain_fn);
    shared[1] = shared[0];
    {
      std::array<thread, 2> droppers{thread(
                                         [](void*) -> DWORD {
                                           for (++go; go.load() < 2;) {
                                           }
                                           shared[0] = nullptr;
                                           return 0;
                                         },
                                         nullptr),
                                     thread(
                                         [](void*) -> DWORD {
                                           for (++go; go.load() < 2;) {
                                           }
                                           shared[1] = nullptr;
                                           return 0;
                                         },
                                         nullptr)};
    }
    if (records_in_use() != 0)
      lost = true;
  }
  CHECK(!lost);
}

TEST_CASE("throw-trace on Windows: eight threads each find every throw of their own") {
  static std::atomic<int> found;
  static std::atomic<unsigned> dropped;
  found = 0;
  dropped = 0;
  {
    const auto body = [](void* which) -> DWORD {
      auto* const mine = which != nullptr ? &throw_plain : &throw_other;
      void (*volatile throws)() = mine;
      for (int i = 0; i < 2000; ++i) {
        const std::exception_ptr held = held_from(throws);
        try {
          rethrow_fn(held);
        } catch (const std::exception& e) {
          if (thrown_by(e, mine))
            ++found;
        }
      }
      dropped += trace::counters().dropped;
      return 0;
    };
    std::array<thread, 8> threads{
        thread(body, nullptr), thread(body, &found), thread(body, nullptr), thread(body, &found),
        thread(body, nullptr), thread(body, &found), thread(body, nullptr), thread(body, &found)};
  }
  CHECK_EQ(found.load(), 8 * 2000);
  CHECK_EQ(dropped.load(), 0u);
  CHECK_EQ(records_in_use(), 0u);
}

TEST_CASE("throw-trace on Windows: RaiseException for anything else is passed on as it is") {
  static ULONG_PTR seen[3];
  static DWORD parameters;
  const auto raise = [] {
    const ULONG_PTR arguments[] = {7, 8, 9};
    __try {
      RaiseException(0xE0001234, 0, 3, arguments);
    } __except (parameters = GetExceptionInformation()->ExceptionRecord->NumberParameters,
                seen[2] = GetExceptionInformation()->ExceptionRecord->ExceptionInformation[2],
                GetExceptionCode() == 0xE0001234 ? EXCEPTION_EXECUTE_HANDLER
                                                 : EXCEPTION_CONTINUE_SEARCH) {
      return true;
    }
    return false;
  };
  CHECK(raise());
  CHECK_EQ(parameters, 3u);
  CHECK_EQ(seen[2], 9u);
  CHECK_EQ(records_in_use(), 0u);
}

namespace {
// Throws from outside any handler, from a handler, or from a handler in that handler.
[[gnu::noinline]] void throws_from(int handlers) {
  if (handlers == 0)
    throw_other_fn();
  try {
    throw_plain_fn();
  } catch (const std::exception&) {
    if (handlers == 1)
      throw_other_fn();
    try {
      throw_plain_fn();
    } catch (const std::exception&) {
      throw_other_fn();
    }
  }
}
void (*volatile throws_from_fn)(int) = throws_from;
} // namespace

TEST_CASE("throw-trace on Windows: a throw from a handler shows the handler, then its "
          "function's caller, and nothing of the runtime between") {
  std::array<trace::record, 3> seen{};
  for (int handlers = 0; handlers < 3; ++handlers) {
    try {
      throws_from_fn(handlers);
    } catch (const std::exception& e) {
      const auto r = trace::find(e);
      REQUIRE(r.has_value());
      CHECK(within(r->frames[0], &throw_other));
      CHECK(!r->truncated);
      seen[static_cast<std::size_t>(handlers)] = *r;
    }
  }
  // The same frames as a throw from outside a handler has, but for the function's own.
  for (const trace::record& r : seen) {
    CHECK_EQ(r.count, seen[0].count);
    for (std::size_t i = 2; i < seen[0].count; ++i)
      CHECK_EQ(r.frames[i], seen[0].frames[i]);
  }
  CHECK(seen[1].frames[1] != seen[0].frames[1]);
  CHECK(seen[2].frames[1] != seen[1].frames[1]);
}
