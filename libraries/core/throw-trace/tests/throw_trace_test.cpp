// throw-trace: what a throw records, which record a catch finds, and when it finds none.
#include <array>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace trace = vtr::throw_trace;

namespace {

// Whether std::current_exception and std::rethrow_exception copy the exception object, each
// copy with a record of its own (Microsoft's C++ runtime).
#ifdef _WIN32
constexpr bool copies = true;
#else
constexpr bool copies = false;
#endif
// The exceptions that can be held, each traced: one that is caught while it is copied takes two
// records.
constexpr std::size_t most_held = trace::hosted_slots - (copies ? 1 : 0);

// The functions a throw passes through, each a frame of its own, through volatile
// pointers so no call is inlined or proved to throw (.claude/rules/tests.md).
[[gnu::noinline]] void inner() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void (*volatile inner_fn)() = inner;
[[gnu::noinline]] void outer() {
  inner_fn();
  asm volatile(""); // keeps the call from being a tail call
}
void (*volatile outer_fn)() = outer;

// Recurses `depth` frames, then raises.
[[gnu::noinline]] int deep(int depth) {
  if (depth == 0)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  int (*volatile self)(int) = deep;
  return self(depth - 1) + 1;
}

struct plain_error : std::exception {
  const char* what() const noexcept override { return "plain"; }
};
[[gnu::noinline]] void throw_plain() { throw plain_error{}; }
void (*volatile throw_plain_fn)() = throw_plain;

// The object that ends while `released` is set, which is the last one, runs the reentrant
// scenario in its destructor.
struct reentrant_error : std::exception {
  static inline bool released = false;
  static inline int destroyed = 0;
  static inline bool traced = false;
  ~reentrant_error() noexcept override {
    if (!released)
      return;
    ++destroyed;
    try {
      throw_plain_fn();
    } catch (const std::exception& e) {
      traced = trace::find(e).has_value();
    }
  }
};
[[gnu::noinline]] void throw_reentrant() { throw reentrant_error{}; }
void (*volatile throw_reentrant_fn)() = throw_reentrant;

// The standard library's own throw: std::out_of_range from inside vector::at.
[[gnu::noinline]] int call_at(const std::vector<int>& v) {
  const int got = v.at(3);
  asm volatile("");
  return got;
}
int (*volatile call_at_fn)(const std::vector<int>&) = call_at;

// A type whose std::exception base is not at its start, so a catch of that base holds
// an address other than the thrown object's (a polymorphic first base: the primary one).
struct payload {
  payload() = default;
  payload(const payload&) = default;
  payload& operator=(const payload&) = default;
  virtual ~payload() = default;
  std::uint64_t words[2] = {1, 2};
};
struct offset_error : payload, std::exception {
  const char* what() const noexcept override { return "offset"; }
};
[[gnu::noinline]] void throw_offset() { throw offset_error{}; }
void (*volatile throw_offset_fn)() = throw_offset;

// Rethrows what its caller is handling, from a frame of its own.
[[gnu::noinline]] void rethrow_current() { throw; }
void (*volatile rethrow_current_fn)() = rethrow_current;
[[gnu::noinline]] void rethrow_held(std::exception_ptr held) { std::rethrow_exception(held); }
void (*volatile rethrow_held_fn)(std::exception_ptr) = rethrow_held;

// Catches inner's raise and throws another object in its place.
[[gnu::noinline]] void translate() {
  try {
    inner_fn();
  } catch (const vtr::state_conflict&) {
    throw plain_error{};
  }
}
void (*volatile translate_fn)() = translate;

// Whether `pc` (a return address) lies in the `size` bytes after `fn`'s entry.
template <class F>
bool within(std::uintptr_t pc, F* fn, std::uintptr_t size = 256) {
  const auto start = reinterpret_cast<std::uintptr_t>(fn);
  return pc > start && pc <= start + size;
}

// Whether any of the record's frames lies in `fn`.
template <class F>
bool passes(const trace::record& r, F* fn) {
  for (std::uint8_t i = 0; i < r.count; ++i)
    if (within(r.frames[i], fn))
      return true;
  return false;
}

} // namespace

TEST_CASE("throw-trace: a raise records the throw site's frames, raise's own first") {
  bool caught = false;
  try {
    outer_fn();
  } catch (const vtr::state_conflict& e) {
    caught = true;
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(r->object == &e);
    REQUIRE(r->count >= 3);
    CHECK(within(r->frames[0], &vtr::raise<vtr::state_conflict>));
    CHECK(within(r->frames[1], &inner));
    CHECK(within(r->frames[2], &outer));
    CHECK(!r->truncated);
  }
  CHECK(caught);
}

TEST_CASE("throw-trace: an application's own throw is recorded, the throwing function first") {
  try {
    throw_plain_fn();
  } catch (const std::exception& e) {
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    REQUIRE(r->count >= 1);
    CHECK(within(r->frames[0], &throw_plain));
  }
}

TEST_CASE("throw-trace: the standard library's throw from vector::at is recorded") {
  const std::vector<int> empty;
  bool caught = false;
  try {
    (void)call_at_fn(empty);
  } catch (const std::out_of_range& e) {
    caught = true;
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(passes(*r, &call_at));
  }
  CHECK(caught);
}

TEST_CASE("throw-trace: a catch of a base at another address finds the thrown object's record") {
  try {
    throw_offset_fn();
  } catch (const std::exception& e) {
    REQUIRE(static_cast<const void*>(&e) != dynamic_cast<const void*>(&e));
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(within(r->frames[0], &throw_offset));
  }
}

TEST_CASE("throw-trace: a stack deeper than max_frames keeps the innermost frames") {
  try {
    (void)deep(40);
  } catch (const vtr::out_of_space& e) {
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK_EQ(r->count, trace::max_frames);
    CHECK(r->truncated);
    CHECK(within(r->frames[1], &deep));
    CHECK(within(r->frames[trace::max_frames - 1], &deep));
  }
}

TEST_CASE("throw-trace: an exception rethrown by throw; shows where it was first thrown") {
  bool caught = false;
  try {
    try {
      outer_fn();
    } catch (const vtr::state_conflict&) {
      rethrow_current_fn();
    }
  } catch (const vtr::state_conflict& e) {
    caught = true;
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(within(r->frames[1], &inner));
    CHECK(!passes(*r, &rethrow_current));
  }
  CHECK(caught);
}

TEST_CASE("throw-trace: a copied exception_ptr rethrown shows where it was first thrown") {
  std::exception_ptr held;
  try {
    outer_fn();
  } catch (const vtr::state_conflict&) {
    held = std::current_exception();
  }
  const std::exception_ptr copy = held; // NOLINT(performance-unnecessary-copy-initialization)
  bool caught = false;
  try {
    rethrow_held_fn(copy);
  } catch (const vtr::state_conflict& e) {
    caught = true;
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(within(r->frames[1], &inner));
    CHECK(!passes(*r, &rethrow_held));
  }
  CHECK(caught);
}

TEST_CASE("throw-trace: an exception caught and replaced by another object shows the "
          "replacement's throw") {
  try {
    translate_fn();
  } catch (const plain_error& e) {
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(within(r->frames[0], &translate));
    CHECK(!passes(*r, &inner));
  }
}

TEST_CASE("throw-trace: find answers the caught exception's record after a newer throw") {
  try {
    outer_fn();
  } catch (const vtr::state_conflict& e) {
    try {
      throw_plain_fn(); // thrown and caught while e is alive: a newer record
    } catch (const std::exception& newer) {
      const auto its_own = trace::find(newer);
      REQUIRE(its_own.has_value());
      CHECK(within(its_own->frames[0], &throw_plain));
    }
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(within(r->frames[1], &inner));
  }
}

TEST_CASE("throw-trace: an exception made by make_exception_ptr was never thrown: no record") {
  const void* earlier = nullptr;
  try {
    throw_plain_fn();
  } catch (const plain_error& e) {
    earlier = &e;
  }
  // Freed at the end of the catch; glibc's malloc gives its address to the next one of its
  // size, so the earlier throw's record is at the made one's address (ASan's quarantine
  // does not reuse it: there the case shows only that the made one has none).
  const std::exception_ptr made = std::make_exception_ptr(plain_error{});
  try {
    std::rethrow_exception(made);
  } catch (const plain_error& e) {
    (void)earlier;
    CHECK(!trace::find(e).has_value());
  }
}

TEST_CASE("throw-trace: a live record survives later throws") {
  try {
    outer_fn();
  } catch (const vtr::state_conflict& first) {
    for (std::size_t i = 0; i < trace::slots; ++i) {
      try {
        throw_plain_fn();
      } catch (const std::exception&) {
      }
    }
    CHECK(trace::find(first).has_value());
  }
}

TEST_CASE("throw-trace: four retained exceptions survive eight later throws") {
  std::array<std::exception_ptr, 4> held;
  std::array<trace::record, 4> original;
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      outer_fn();
    } catch (const vtr::state_conflict& e) {
      held[i] = std::current_exception();
      const auto r = trace::find(e);
      REQUIRE(r.has_value());
      CHECK_EQ(r->object, static_cast<const void*>(&e));
      original[i] = *r;
    }
  }
  for (int i = 0; i < 8; ++i) {
    try {
      throw_plain_fn();
    } catch (const std::exception& e) {
      CHECK(trace::find(e).has_value());
    }
  }
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      rethrow_held_fn(held[i]);
    } catch (const std::exception& e) {
      const auto r = trace::find(e);
      REQUIRE(r.has_value());
      CHECK_EQ(r->object, copies ? static_cast<const void*>(&e) : original[i].object);
      CHECK_EQ(r->count, original[i].count);
      for (std::size_t frame = 0; frame < r->count; ++frame)
        CHECK_EQ(r->frames[frame], original[i].frames[frame]);
    }
  }
}

TEST_CASE("throw-trace: every one of a thousand held exceptions has its trace") {
  // Past the table's static records and several blocks more; twice, since blocks are kept.
  static_assert(trace::hosted_slots < 100);
  for (int round = 0; round < 2; ++round) {
    std::vector<std::exception_ptr> held;
    const auto before = trace::counters().dropped;
    for (int i = 0; i < 1000; ++i) {
      try {
        if (i % 2 == 0)
          throw_plain_fn();
        else
          outer_fn();
      } catch (const std::exception& e) {
        held.push_back(std::current_exception());
        REQUIRE(trace::find(e).has_value());
      }
    }
    CHECK_EQ(trace::counters().dropped, before);
    // Each its own: the two kinds' first frames differ, and only one is a raise's.
    const auto plain = trace::find(held[0]), raised = trace::find(held[1]);
    REQUIRE(plain.has_value());
    REQUIRE(raised.has_value());
    CHECK(plain->frames[0] != raised->frames[0]);
    std::size_t wrong = 0;
    for (std::size_t i = 0; i < held.size(); ++i) {
      const auto r = trace::find(held[i]);
      wrong += !r || r->frames[0] != (i % 2 == 0 ? plain : raised)->frames[0];
    }
    CHECK_EQ(wrong, 0u);
  }
}

TEST_CASE("throw-trace: an exception_ptr finds the trace of what it holds") {
  CHECK(!trace::find(std::exception_ptr()).has_value());
  CHECK(!trace::find(std::make_exception_ptr(1)).has_value());
  void (*volatile raise_int)() = +[] { throw 7; }; // no std::exception
  std::exception_ptr held;
  try {
    raise_int();
  } catch (...) {
    held = std::current_exception();
  }
  const auto r = trace::find(held);
  REQUIRE(r.has_value());
  CHECK(r->count > 1);
  CHECK(!trace::find(std::exception_ptr()).has_value());
}

TEST_CASE("throw-trace: null destructors release their table entries") {
  try {
    // An int's ABI throw has a null destructor.
    void (*volatile raise_int)() = +[] { throw 7; };
    raise_int();
  } catch (int) {
    CHECK(trace::find(std::current_exception()).has_value());
  }
  // As above, glibc's malloc gives the freed one's address to the next of its size.
  CHECK(!trace::find(std::make_exception_ptr(7)).has_value());
}

TEST_CASE("throw-trace: final original destructor may throw and catch reentrantly") {
  std::array<std::exception_ptr, most_held> held;
  reentrant_error::destroyed = 0;
  reentrant_error::traced = false;
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      if (i == 0)
        throw_reentrant_fn();
      throw_plain_fn();
    } catch (const std::exception&) {
      held[i] = std::current_exception();
    }
  }
  const auto before = trace::counters().dropped;
  CHECK_EQ(reentrant_error::destroyed, 0);
  reentrant_error::released = true;
  // The static records are full: the destructor's throw takes the one just released.
  if (copies) {
    try {
      throw_plain_fn(); // takes the last record
    } catch (const std::exception&) {
      held[0] = nullptr;
    }
  } else {
    held[0] = nullptr;
  }
  CHECK_EQ(reentrant_error::destroyed, 1);
  CHECK(reentrant_error::traced);
  CHECK_EQ(trace::counters().dropped, before);
  reentrant_error::released = false;
}

TEST_CASE("throw-trace: every throw is counted") {
  const std::uint32_t before = trace::counters().thrown;
  for (int i = 0; i < 3; ++i) {
    try {
      outer_fn();
    } catch (const vtr::failure&) {
    }
  }
  try {
    throw_plain_fn();
  } catch (const std::exception&) {
  }
  CHECK_EQ(trace::counters().thrown, before + 4);
  CHECK_EQ(trace::counters().torn, 0u);
}
