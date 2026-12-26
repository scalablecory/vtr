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

namespace png {
// A library that lists its codes with their texts.
enum class error : std::uint8_t { not_png = 1, cut_short };
constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>(
      "png", {{error::not_png, "not a PNG file"}, {error::cut_short, "the file is cut short"}});
}
} // namespace png

// Which values have a name, wherever the enum stands and whatever its type is.
namespace {
enum class plain : std::uint8_t { a1 = 1, _under = 2, größe = 3, x = ',', last = 255 };
struct outer {
  enum class inner : signed char { minus = -3, zero = 0, e2 = 'e' };
};
enum class wide : std::uint16_t { two = 2, same = 2, beyond = 300 };
template <class E>
consteval int named(std::initializer_list<int> values) {
  int all = 0, expected = 0;
  for (const bool one : vtr::core_detail::named_values_of<E>.named)
    all += one;
  for (const int value : values)
    expected += vtr::core_detail::named_values_of<E>.named[value & 255];
  return all == expected ? all : -1;
}
static_assert(named<plain>({1, 2, 3, ',', 255}) == 5);
static_assert(named<outer::inner>({-3, 0, 'e'}) == 3);
static_assert(named<wide>({2}) == 1); // 300 is not looked at
} // namespace

namespace shelf {
// One that lists them and has an errc of its own for each.
enum class error : std::uint16_t { missing = 300, taken = 1 };
constexpr vtr::error_list<error, 2> errors_of(error) noexcept {
  return {"shelf", {{error::missing, "no such book"}, {error::taken, "the book is lent"}}};
}
constexpr vtr::errc to_errc(error e) noexcept {
  return e == error::missing ? vtr::errc::not_found : vtr::errc::exists;
}
} // namespace shelf

static_assert(vtr::library_error<demo::error>);
static_assert(!vtr::library_error<vtr::errc>);
static_assert(!vtr::library_error<int>);
static_assert(vtr::listed_error<png::error> && !vtr::library_error<png::error>);
static_assert(vtr::listed_error<shelf::error>);
static_assert(!vtr::listed_error<demo::error> && !vtr::listed_error<vtr::errc> &&
              !vtr::listed_error<int>);

// A kind without a usual code is not raised without one.
template <class Kind>
concept raised_without_a_code = requires { Kind::usual; };
static_assert(!raised_without_a_code<vtr::state_conflict>);
static_assert(!raised_without_a_code<vtr::connection_failure>);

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

TEST_CASE("failure: a listed code carries its text, its library and the kind's usual errc") {
  bool png_not = false, png_cut = false;
  void (*volatile fp)() = [] { vtr::raise<vtr::malformed_data>(png::error::cut_short); };
  try {
    fp();
  } catch (const vtr::malformed_data& e) {
    CHECK(std::strcmp(e.what(), "the file is cut short") == 0);
    CHECK(e.code() == vtr::errc::malformed);
    CHECK_EQ(e.detail(), 2);
    REQUIRE(e.domain() != nullptr);
    CHECK(std::strcmp(e.domain()->name, "png") == 0);
    png_not = e.is(png::error::not_png);
    png_cut = e.is(png::error::cut_short);
    CHECK(!e.is(demo::error::full)); // 2 in another library, listed or not
  }
  CHECK(png_cut);
  CHECK(!png_not);
  const seen other = observe([] { vtr::raise<vtr::io_failure>(png::error::not_png); });
  CHECK(other.code == vtr::errc::io_failure); // the kind that is thrown decides
  CHECK(std::strcmp(other.what, "not a PNG file") == 0);
  CHECK(!other.demo_exists); // 1 in another library
}

TEST_CASE("failure: is() with a listed code tells it from the same number of another library") {
  bool other_listed = true, itself = false;
  void (*volatile fp)() = [] { vtr::raise<vtr::malformed_data>(shelf::error::taken); };
  try {
    fp();
  } catch (const vtr::malformed_data& e) {
    CHECK_EQ(e.detail(), static_cast<std::uint16_t>(png::error::not_png)); // both are 1
    other_listed = e.is(png::error::not_png);
    itself = e.is(shelf::error::taken);
  }
  CHECK(itself);
  CHECK(!other_listed);
}

TEST_CASE("failure: a listed code that has an errc of its own is thrown with that") {
  const seen missing = observe([] { vtr::raise<vtr::state_conflict>(shelf::error::missing); });
  CHECK(missing.code == vtr::errc::not_found);
  CHECK_EQ(missing.detail, 300); // past 8 bits
  CHECK(std::strcmp(missing.what, "no such book") == 0);
  const seen taken = observe([] { vtr::raise<vtr::malformed_data>(shelf::error::taken); });
  CHECK(taken.code == vtr::errc::exists); // and not malformed_data's usual one
}

TEST_CASE("failure: a value that is none of its library's codes is an unknown error") {
  const seen s = observe([] { vtr::raise<vtr::malformed_data>(static_cast<png::error>(3)); });
  CHECK_EQ(s.detail, 3);
  CHECK(std::strcmp(s.what, "unknown error") == 0);
}

TEST_CASE("failure: raise without a code throws the kind with its usual one") {
  const auto usual = [](void (*f)()) {
    const seen s = observe(f);
    CHECK(s.domain == nullptr);
    CHECK_EQ(s.detail, 0);
    return s.code;
  };
  CHECK(usual([] { vtr::raise<vtr::io_failure>(); }) == vtr::errc::io_failure);
  CHECK(usual([] { vtr::raise<vtr::protocol_failure>(); }) == vtr::errc::protocol_violation);
  CHECK(usual([] { vtr::raise<vtr::malformed_data>(); }) == vtr::errc::malformed);
  CHECK(usual([] { vtr::raise<vtr::authentication_failure>(); }) == vtr::errc::authentication);
  CHECK(usual([] { vtr::raise<vtr::invalid_argument>(); }) == vtr::errc::invalid_argument);
  CHECK(usual([] { vtr::raise<vtr::out_of_space>(); }) == vtr::errc::no_space);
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
