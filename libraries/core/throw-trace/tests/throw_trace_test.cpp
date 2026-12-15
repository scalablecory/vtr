// throw-trace: what a raise records, which record a catch finds, and when it finds none.
#include <cstdint>
#include <exception>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace trace = vtr::throw_trace;

namespace {

enum class demo_error : std::uint16_t { stuck = 7, gone = 9 };
const char* describe_demo(std::uint16_t detail) noexcept { return detail == 7 ? "stuck" : "gone"; }
constexpr vtr::error_domain demo_domain{"demo", describe_demo};
constexpr const vtr::error_domain& domain_of(demo_error) noexcept { return demo_domain; }
constexpr vtr::errc to_errc(demo_error) noexcept { return vtr::errc::io_failure; }

// The functions a raise passes through, each a frame of its own, through volatile
// pointers so no call is inlined or proved to throw (.claude/rules/tests.md).
[[gnu::noinline]] void inner() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void (*volatile inner_fn)() = inner;
[[gnu::noinline]] void outer() {
  inner_fn();
  asm volatile(""); // keeps the call from being a tail call
}
void (*volatile outer_fn)() = outer;

[[gnu::noinline]] void raise_domain(demo_error e) { vtr::raise<vtr::io_failure>(e); }
void (*volatile raise_domain_fn)(demo_error) = raise_domain;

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

// Whether `pc` (a return address) lies in the `size` bytes after `fn`'s entry.
template <class F>
bool within(std::uintptr_t pc, F* fn, std::uintptr_t size = 256) {
  const auto start = reinterpret_cast<std::uintptr_t>(fn);
  return pc > start && pc <= start + size;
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
    CHECK(*r->kind == typeid(vtr::state_conflict));
    CHECK(r->code == vtr::errc::closed);
    CHECK(r->domain == nullptr);
    REQUIRE(r->count >= 3);
    CHECK(within(r->frames[0], &vtr::raise<vtr::state_conflict>));
    CHECK(within(r->frames[1], &inner));
    CHECK(within(r->frames[2], &outer));
    CHECK(!r->truncated);
  }
  CHECK(caught);
}

TEST_CASE("throw-trace: a library's code is recorded with its domain and detail") {
  try {
    raise_domain_fn(demo_error::gone);
  } catch (const vtr::io_failure& e) {
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(r->domain == &demo_domain);
    CHECK_EQ(r->detail, 9u);
    CHECK(within(r->frames[1], &raise_domain));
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

TEST_CASE("throw-trace: find takes the newest record of the same raise, not another's") {
  try {
    raise_domain_fn(demo_error::stuck);
  } catch (const vtr::failure&) {
  }
  try {
    outer_fn();
  } catch (const vtr::failure&) {
  }
  try {
    raise_domain_fn(demo_error::gone);
  } catch (const vtr::io_failure& e) {
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK_EQ(r->detail, 9u); // not the earlier `stuck`, though its kind and errc are the same
    CHECK(within(r->frames[1], &raise_domain));
  }
}

[[gnu::noinline]] void raise_exists() { vtr::raise<vtr::state_conflict>(vtr::errc::exists); }
void (*volatile raise_exists_fn)() = raise_exists;

TEST_CASE("throw-trace: find skips a newer record of the same kind with another code or detail") {
  try {
    outer_fn(); // state_conflict, closed
  } catch (const vtr::state_conflict& e) {
    try {
      raise_exists_fn(); // state_conflict too, exists: raised and caught inside
    } catch (const vtr::failure&) {
    }
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK(r->code == vtr::errc::closed);
    CHECK(within(r->frames[1], &inner));
  }
  try {
    raise_domain_fn(demo_error::gone);
  } catch (const vtr::io_failure& e) {
    try {
      raise_domain_fn(demo_error::stuck); // the same kind, errc and domain; another detail
    } catch (const vtr::failure&) {
    }
    const auto r = trace::find(e);
    REQUIRE(r.has_value());
    CHECK_EQ(r->detail, 9u);
  }
}

TEST_CASE("throw-trace: a record overwritten by slots later raises is not found") {
  try {
    raise_domain_fn(demo_error::stuck);
  } catch (const vtr::io_failure& first) {
    const vtr::io_failure kept = first;
    for (std::size_t i = 0; i < trace::slots; ++i) {
      try {
        outer_fn();
      } catch (const vtr::failure&) {
      }
    }
    CHECK(!trace::find(kept).has_value());
  }
}

TEST_CASE("throw-trace: an exception not raised through vtr::raise has no record") {
  const std::uint32_t before = trace::counters().raised;
  try {
    throw_plain_fn();
  } catch (const std::exception& e) {
    CHECK(!trace::find(e).has_value());
  }
  CHECK_EQ(trace::counters().raised, before);
}

TEST_CASE("throw-trace: every raise is counted") {
  const std::uint32_t before = trace::counters().raised;
  for (int i = 0; i < 3; ++i) {
    try {
      outer_fn();
    } catch (const vtr::failure&) {
    }
  }
  CHECK_EQ(trace::counters().raised, before + 3);
  CHECK_EQ(trace::counters().torn, 0u);
}
