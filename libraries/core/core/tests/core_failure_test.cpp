// vtr/core/failure.hpp: the kinds' shape (decision 0096 item 9), raise with a code and with
// a library's code, matching by kind, by root and as std::exception, is() and what().
// Every throw goes through a volatile function pointer, so the compiler cannot see which
// handler runs and delete the others.
#include <cstring>
#include <exception>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>

namespace demo {
// A library's codes, as a library declares them beside its own enum.
enum class error : std::uint16_t { exists = 1, full = 2, bad_entry = 700 };
inline const char* describe(std::uint16_t detail) noexcept {
  switch (static_cast<error>(detail)) {
  case error::exists:
    return "demo: exists";
  case error::full:
    return "demo: full";
  case error::bad_entry:
    return "demo: bad entry";
  }
  return "demo: unknown";
}
inline constexpr vtr::error_domain domain{"demo", &describe};
constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }
constexpr vtr::errc to_errc(error e) noexcept {
  switch (e) {
  case error::exists:
    return vtr::errc::exists;
  case error::full:
    return vtr::errc::no_space;
  case error::bad_entry:
    return vtr::errc::malformed;
  }
  return vtr::errc::io_failure;
}
} // namespace demo

namespace other {
// A second library whose code has the same value as one of demo's.
enum class error : std::uint8_t { exists = 1 };
inline const char* describe(std::uint16_t) noexcept { return "other: exists"; }
inline constexpr vtr::error_domain domain{"other", &describe};
constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }
constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::exists; }
} // namespace other

static_assert(vtr::library_error<demo::error>);
static_assert(!vtr::library_error<vtr::errc>);
static_assert(!vtr::library_error<int>);

// Item 9's shape, for every kind.
template <class... K>
constexpr bool all_kinds = (vtr::failure_kind<K> && ...);
static_assert(all_kinds<vtr::io_failure, vtr::connection_failure, vtr::protocol_failure,
                        vtr::malformed_data, vtr::authentication_failure, vtr::state_conflict,
                        vtr::invalid_argument, vtr::out_of_space>);
static_assert(sizeof(vtr::io_failure) <= sizeof(std::exception) + 2 * sizeof(void*));
#if defined(__GLIBCXX__) // the library of every no-OS image, whose exception slots are sized for it
static_assert(sizeof(vtr::io_failure) <= 32);
#endif
static_assert(std::is_nothrow_copy_constructible_v<vtr::state_conflict>);
static_assert(std::is_base_of_v<std::exception, vtr::failure>);
// The root is never thrown on its own: only its kinds are constructible.
static_assert(
    !std::is_constructible_v<vtr::failure, vtr::errc, const vtr::error_domain*, std::uint16_t>);
static_assert(!vtr::failure_kind<vtr::failure>);

namespace {
void raise_closed() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void raise_demo_exists() { vtr::raise<vtr::state_conflict>(demo::error::exists); }
void raise_demo_full() { vtr::raise<vtr::out_of_space>(demo::error::full); }
void raise_bad_entry() { vtr::raise<vtr::malformed_data>(demo::error::bad_entry); }
void raise_reset() { vtr::raise<vtr::connection_failure>(vtr::errc::connection_reset); }

// Which handler took an exception.
enum class caught : std::uint8_t { nothing, state_conflict, out_of_space, failure, exception };
// Calls `f` and says which handler took what it threw.
caught call(void (*f)()) {
  void (*volatile fp)() = f;
  try {
    fp();
  } catch (const vtr::state_conflict&) {
    return caught::state_conflict;
  } catch (const vtr::out_of_space&) {
    return caught::out_of_space;
  } catch (const vtr::failure&) {
    return caught::failure;
  } catch (const std::exception&) {
    return caught::exception;
  }
  return caught::nothing;
}

// What `f` threw, caught as the root (a copy: the kinds are copyable).
struct seen {
  vtr::errc code{};
  const vtr::error_domain* domain = nullptr;
  std::uint16_t detail = 0;
  const char* what = "";
  bool closed = false, exists = false, demo_exists = false, other_exists = false;
};
seen observe(void (*f)()) {
  void (*volatile fp)() = f;
  seen s;
  try {
    fp();
  } catch (const vtr::failure& e) {
    s = {e.code(),
         e.domain(),
         e.detail(),
         e.what(),
         e.is(vtr::errc::closed),
         e.is(vtr::errc::exists),
         e.is(demo::error::exists),
         e.is(other::error::exists)};
  }
  return s;
}
} // namespace

TEST_CASE(
    "failure: raise throws the kind it names, caught by kind, by root and as std::exception") {
  CHECK(call(&raise_closed) == caught::state_conflict);
  CHECK(call(&raise_demo_full) == caught::out_of_space);
  CHECK(call(&raise_bad_entry) == caught::failure); // no handler for malformed_data: the root's
  void (*volatile fp)() = &raise_reset;
  bool as_exception = false;
  try {
    fp();
  } catch (const std::exception& e) {
    as_exception = std::strcmp(e.what(), "connection reset") == 0;
  }
  CHECK(as_exception);
}

TEST_CASE("failure: a code without a domain has no detail, and what() is the code's name") {
  const seen s = observe(&raise_closed);
  CHECK(s.code == vtr::errc::closed);
  CHECK(s.domain == nullptr);
  CHECK_EQ(s.detail, 0);
  CHECK(std::strcmp(s.what, "closed") == 0);
  CHECK(s.closed);
  CHECK(!s.exists);
  CHECK(!s.demo_exists);
}

TEST_CASE("failure: a library's code carries its errc, domain and detail; what() describes it") {
  const seen s = observe(&raise_demo_exists);
  CHECK(s.code == vtr::errc::exists);
  CHECK(s.domain == &demo::domain);
  CHECK_EQ(s.detail, 1);
  CHECK(std::strcmp(s.what, "demo: exists") == 0);
  CHECK(s.exists);
  CHECK(s.demo_exists);
  CHECK(!s.closed);
  const seen wide = observe(&raise_bad_entry); // a detail past 8 bits survives
  CHECK_EQ(wide.detail, 700);
  CHECK(wide.code == vtr::errc::malformed);
  CHECK(std::strcmp(wide.what, "demo: bad entry") == 0);
}

TEST_CASE("failure: is() tells two libraries' codes of the same value apart by domain") {
  const seen s = observe(&raise_demo_exists);
  CHECK(s.demo_exists);
  CHECK(!s.other_exists);
  const seen full = observe(&raise_demo_full); // same domain, another code
  CHECK(!full.demo_exists);
}

TEST_CASE("failure: every code has a name, and a value outside the enum is unknown") {
  for (int c = static_cast<int>(vtr::errc::canceled);
       c <= static_cast<int>(vtr::errc::no_descriptors); ++c)
    CHECK(std::strcmp(vtr::errc_name(static_cast<vtr::errc>(c)), "unknown") != 0);
  CHECK(std::strcmp(vtr::errc_name(static_cast<vtr::errc>(0)), "unknown") == 0);
  CHECK(vtr::to_string(vtr::errc::no_space) == "no space");
  CHECK(vtr::to_string(vtr::errc::io_failure) == "I/O failure");
  CHECK(vtr::to_string(vtr::errc::no_descriptors) == "no descriptors");
}
