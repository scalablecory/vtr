// throw-trace causes: the nest std::throw_with_nested builds, walked by cause_of, each
// level's trace found by find.
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace trace = vtr::throw_trace;

namespace {

// The application's own wrapper types: not final, so std::throw_with_nested nests.
struct load_failed : std::exception {
  const char* what() const noexcept override { return "load failed"; }
};
struct request_failed : std::exception {
  const char* what() const noexcept override { return "request failed"; }
};

// The functions the three throws pass through, each a frame of its own, through volatile
// pointers so no call is inlined or proved to throw (.claude/rules/tests.md).
[[gnu::noinline]] void read_block() { vtr::raise<vtr::io_failure>(vtr::errc::io_failure); }
void (*volatile read_block_fn)() = read_block;
[[gnu::noinline]] void load() {
  try {
    read_block_fn();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile load_fn)() = load;
[[gnu::noinline]] void serve() {
  try {
    load_fn();
  } catch (const load_failed&) {
    std::throw_with_nested(request_failed{});
  }
}
void (*volatile serve_fn)() = serve;

// Wraps a vtr kind, which is final, around a cause.
[[gnu::noinline]] void wrap_with_kind() {
  try {
    read_block_fn();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(vtr::state_conflict(vtr::errc::closed));
  }
}
void (*volatile wrap_with_kind_fn)() = wrap_with_kind;

// Wraps a cause not derived from std::exception.
[[gnu::noinline]] void wrap_int() {
  try {
    throw 7;
  } catch (int) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile wrap_int_fn)() = wrap_int;

// A failure whose std::exception is not at its start.
struct number_first {
  virtual ~number_first() = default;
  int number = 42;
};
struct numbered_failure : number_first, std::exception {
  const char* what() const noexcept override { return "numbered"; }
  int number_after = 43;
};
[[gnu::noinline]] void wrap_numbered() {
  try {
    throw numbered_failure{};
  } catch (const numbered_failure&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile wrap_numbered_fn)() = wrap_numbered;

// A failure whose std::exception is a virtual base.
struct shared_base : virtual std::exception {
  const char* what() const noexcept override { return "shared"; }
  int number = 44;
};
[[gnu::noinline]] void wrap_shared() {
  try {
    throw shared_base{};
  } catch (const shared_base&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile wrap_shared_fn)() = wrap_shared;

// A failure whose copy throws something else while `copies_throw` is set.
bool copies_throw = false;
struct copied_once : std::exception {
  copied_once() = default;
  copied_once(const copied_once& other) : std::exception(other) {
    if (copies_throw)
      throw 7;
  }
  copied_once& operator=(const copied_once&) = delete;
  const char* what() const noexcept override { return "copied once"; }
};
[[gnu::noinline]] void wrap_copied() {
  try {
    throw copied_once{};
  } catch (const copied_once&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile wrap_copied_fn)() = wrap_copied;

// Writes over what earlier calls left on the stack.
[[gnu::noinline]] void overwrite_stack() {
  volatile unsigned char used[32768];
  for (volatile unsigned char& byte : used)
    byte = 0xdd;
}
void (*volatile overwrite_stack_fn)() = overwrite_stack;

// `thrown`'s trace. A system without a capture has none, and says so.
std::optional<trace::record> trace_of(const std::exception& thrown) {
  const auto found = trace::find(thrown);
  CHECK_EQ(found.has_value(), trace::captures);
  return found;
}

// Whether `pc` (a return address) lies in the `size` bytes after `fn`'s entry.
template <class F>
bool within(std::uintptr_t pc, F* fn, std::uintptr_t size = 256) {
  const auto start = reinterpret_cast<std::uintptr_t>(fn);
  return pc > start && pc <= start + size;
}

// The bytes after a wrapping function's entry that hold its call sites: the handler that
// calls throw_with_nested lies past 256 bytes under ASan's instrumentation.
#if defined(__SANITIZE_ADDRESS__)
constexpr std::uintptr_t wrapper_size = 2048;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr std::uintptr_t wrapper_size = 2048;
#else
constexpr std::uintptr_t wrapper_size = 256;
#endif
#else
constexpr std::uintptr_t wrapper_size = 256;
#endif

// Whether any of the record's frames lies in `fn`.
template <class F>
bool passes(const trace::record& r, F* fn) {
  for (std::uint8_t i = 0; i < r.count; ++i)
    if (within(r.frames[i], fn, wrapper_size))
      return true;
  return false;
}

} // namespace

// The failure kinds cannot be a nest's outer exception (causes.hpp): throw_with_nested
// throws a final class as it is, its cause dropped.
static_assert(std::is_final_v<vtr::state_conflict> && std::is_final_v<vtr::io_failure>);

TEST_CASE("throw-trace causes: two wraps give three exceptions, each with its own trace") {
  bool caught = false;
  try {
    serve_fn();
  } catch (const std::exception& outer) {
    caught = true;
    CHECK(dynamic_cast<const request_failed*>(&outer) != nullptr);
    const auto outer_trace = trace_of(outer);
    if (outer_trace)
      CHECK(passes(*outer_trace, &serve));

    const trace::cause middle = trace::cause_of(outer);
    REQUIRE(middle.nested);
    REQUIRE(middle.exception != nullptr);
    CHECK(dynamic_cast<const load_failed*>(middle.exception) != nullptr);
    CHECK_EQ(std::string_view(middle.exception->what()), std::string_view("load failed"));
    const auto middle_trace = trace_of(*middle.exception);
    if (middle_trace && outer_trace) {
      CHECK(passes(*middle_trace, &load));
      // Each cause was thrown deeper than what it caused: its own trace, not the outer's.
      CHECK(middle_trace->count > outer_trace->count);
    }

    const trace::cause inner = trace::cause_of(*middle.exception);
    REQUIRE(inner.nested);
    REQUIRE(inner.exception != nullptr);
    const auto* kind = dynamic_cast<const vtr::io_failure*>(inner.exception);
    REQUIRE(kind != nullptr);
    CHECK(kind->code() == vtr::errc::io_failure);
    const auto inner_trace = trace_of(*inner.exception);
    if (inner_trace && middle_trace) {
      REQUIRE(inner_trace->count >= 2);
      CHECK(within(inner_trace->frames[0], &vtr::raise<vtr::io_failure>));
      CHECK(within(inner_trace->frames[1], &read_block));
      CHECK(inner_trace->count > middle_trace->count);
    }

    const trace::cause none = trace::cause_of(*inner.exception);
    CHECK(!none.nested);
    CHECK(none.exception == nullptr);
  }
  CHECK(caught);
}

TEST_CASE("throw-trace causes: a cause stays the same object, its trace found again") {
  try {
    serve_fn();
  } catch (const std::exception& outer) {
    const trace::cause first = trace::cause_of(outer);
    const trace::cause again = trace::cause_of(outer);
    REQUIRE(first.exception != nullptr);
    CHECK(first.exception == again.exception);
    if (const auto r = trace_of(*again.exception))
      CHECK(r->object == static_cast<const void*>(first.exception));
  }
}

TEST_CASE("throw-trace causes: a cause is the nest's own object, whole after the call returns, "
          "wherever in it the std::exception is") {
  try {
    wrap_numbered_fn();
  } catch (const std::exception& outer) {
    const trace::cause c = trace::cause_of(outer);
    REQUIRE(c.exception != nullptr);
    overwrite_stack_fn();
    const auto* whole = dynamic_cast<const numbered_failure*>(c.exception);
    REQUIRE(whole != nullptr);
    CHECK_EQ(whole->number, 42);
    CHECK_EQ(whole->number_after, 43);
    CHECK_EQ(std::string_view(whole->what()), std::string_view("numbered"));
    CHECK(static_cast<const void*>(whole) != static_cast<const void*>(c.exception));
  }
}

TEST_CASE("throw-trace causes: a cause whose std::exception is a virtual base is found in it") {
  bool caught = false;
  try {
    wrap_shared_fn();
  } catch (const std::exception& outer) {
    caught = true;
    const trace::cause c = trace::cause_of(outer);
    REQUIRE(c.exception != nullptr);
    const auto* whole = dynamic_cast<const shared_base*>(c.exception);
    REQUIRE(whole != nullptr);
    CHECK_EQ(whole->number, 44);
  }
  CHECK(caught);
}

TEST_CASE("throw-trace causes: a cause whose copy would throw is named without one") {
  bool caught = false;
  try {
    wrap_copied_fn();
  } catch (const std::exception& outer) {
    caught = true;
    copies_throw = true;
    const trace::cause c = trace::cause_of(outer);
    copies_throw = false;
    REQUIRE(c.exception != nullptr);
    CHECK_EQ(std::string_view(c.exception->what()), std::string_view("copied once"));
  }
  CHECK(caught);
}

TEST_CASE("throw-trace causes: an exception thrown outside a nest has no cause") {
  try {
    read_block_fn();
  } catch (const std::exception& e) {
    const trace::cause c = trace::cause_of(e);
    CHECK(!c.nested);
    CHECK(c.exception == nullptr);
  }
}

TEST_CASE("throw-trace causes: a nest made outside any handler holds no cause") {
  struct empty_nest : std::exception, std::nested_exception {};
  try {
    throw empty_nest{};
  } catch (const std::exception& e) {
    const trace::cause c = trace::cause_of(e);
    CHECK(!c.nested);
    CHECK(c.exception == nullptr);
  }
}

TEST_CASE("throw-trace causes: a cause not derived from std::exception is there, unnamed") {
  try {
    wrap_int_fn();
  } catch (const std::exception& e) {
    const trace::cause c = trace::cause_of(e);
    CHECK(c.nested);
    CHECK(c.exception == nullptr);
  }
}

TEST_CASE("throw-trace causes: a nest is made around the class throw_with_nested was given") {
  try {
    serve_fn();
  } catch (const std::exception& outer) {
    CHECK(typeid(outer) != typeid(request_failed)); // the runtime's nest type
    CHECK(trace::made_around(outer) == typeid(request_failed));
    const trace::cause middle = trace::cause_of(outer);
    REQUIRE(middle.exception != nullptr);
    CHECK(trace::made_around(*middle.exception) == typeid(load_failed));
    const trace::cause inner = trace::cause_of(*middle.exception);
    REQUIRE(inner.exception != nullptr);
    CHECK(trace::made_around(*inner.exception) == typeid(vtr::io_failure));
  }
}

TEST_CASE("throw-trace causes: a class of the application's that derives from "
          "nested_exception is named as itself") {
  struct own_nest : std::exception, std::nested_exception {};
  try {
    throw own_nest{};
  } catch (const std::exception& e) {
    CHECK(trace::made_around(e) == typeid(own_nest));
  }
}

TEST_CASE("throw-trace causes: a failure kind thrown with throw_with_nested drops its cause") {
  bool caught = false;
  try {
    wrap_with_kind_fn();
  } catch (const vtr::state_conflict& e) {
    caught = true;
    CHECK(dynamic_cast<const std::nested_exception*>(&e) == nullptr);
    CHECK(!trace::cause_of(e).nested);
  }
  CHECK(caught);
}
