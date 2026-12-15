// Writing numbers: integers of every width, padded or not, and doubles to a fixed number
// of fraction digits. The oracles are libstdc++'s `std::to_chars` for integers and
// glibc's `snprintf("%.*f")` for fixed doubles (it rounds the exact binary value, ties to
// even), neither the code under test; each output is written into an exact-size heap
// buffer, so ASan sees a write past it.
#include <bit>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::charconv;

namespace {

// Whether `f` panics (it runs in a child process, which must not return). Mirrored in
// `libraries/formats/json/tests/json_writer_test.cpp`: change both.
template <class F>
bool panics(F f) {
  const pid_t pid = fork();
  if (pid == 0) {
    const rlimit no_core{0, 0}; // no core dump: writing one takes about a second
    setrlimit(RLIMIT_CORE, &no_core);
    f();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

// SplitMix64: a fixed-seed source of bit patterns.
struct splitmix {
  std::uint64_t state;
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
  }
};

template <class T>
std::string integer_text(T value, std::size_t min_digits = 1) {
  std::vector<char> out(max_integer_chars<T> + min_digits);
  const std::size_t n = format_integer(value, out, min_digits);
  return {out.data(), n};
}

template <class T>
std::string reference(T value) {
  char buf[32];
  const auto r = std::to_chars(buf, buf + sizeof buf, value);
  return {buf, r.ptr};
}

// Every width's limits written as std::to_chars writes them, in exactly
// max_integer_chars, and read back.
template <class T>
int integer_limit_mismatches() {
  int mismatches = 0;
  for (const T v : {std::numeric_limits<T>::min(), std::numeric_limits<T>::max(), T{0}, T{1},
                    static_cast<T>(std::numeric_limits<T>::max() / 10)}) {
    std::vector<char> out(max_integer_chars<T>);
    const std::size_t n = format_integer(v, out);
    const std::string text(out.data(), n);
    if (text != reference(v) || to_integer<T>(text) != v)
      ++mismatches;
  }
  if (reference(std::numeric_limits<T>::min()).size() > max_integer_chars<T> ||
      reference(std::numeric_limits<T>::max()).size() > max_integer_chars<T>)
    ++mismatches;
  return mismatches;
}

std::string fixed(double v, int digits) {
  std::vector<char> out(max_fixed_chars(digits));
  const std::size_t n = format_fixed(v, digits, out);
  return {out.data(), n};
}

std::string fixed_reference(double v, int digits) {
  std::string buf(max_fixed_chars(digits) + 1, '\0');
  const int n = std::snprintf(buf.data(), buf.size(), "%.*f", digits, v);
  buf.resize(static_cast<std::size_t>(n));
  return buf;
}

} // namespace

TEST_CASE("integers of every width are written as std::to_chars writes them") {
  CHECK_EQ(integer_limit_mismatches<signed char>(), 0);
  CHECK_EQ(integer_limit_mismatches<unsigned char>(), 0);
  CHECK_EQ(integer_limit_mismatches<short>(), 0);
  CHECK_EQ(integer_limit_mismatches<unsigned short>(), 0);
  CHECK_EQ(integer_limit_mismatches<int>(), 0);
  CHECK_EQ(integer_limit_mismatches<unsigned>(), 0);
  CHECK_EQ(integer_limit_mismatches<long>(), 0);
  CHECK_EQ(integer_limit_mismatches<unsigned long long>(), 0);
  CHECK_EQ(integer_limit_mismatches<long long>(), 0);
  CHECK_EQ(max_integer_chars<std::int64_t>, std::size_t{20});
  CHECK_EQ(max_integer_chars<std::uint64_t>, std::size_t{20});
  CHECK_EQ(max_integer_chars<std::int8_t>, std::size_t{4});
  splitmix rng{4};
  int mismatches = 0;
  for (int i = 0; i < 100'000; ++i) {
    const std::uint64_t bits = rng.next() >> (rng.next() % 64); // every magnitude
    const auto s = static_cast<std::int64_t>(bits) * (i % 2 == 0 ? 1 : -1);
    if (integer_text(bits) != reference(bits) || integer_text(s) != reference(s))
      ++mismatches;
  }
  CHECK_EQ(mismatches, 0);
  constexpr auto at_compile_time = [] {
    char out[4] = {};
    return format_integer(-42, out) == 3 && out[0] == '-' && out[1] == '4' && out[2] == '2';
  };
  static_assert(at_compile_time());
}

TEST_CASE("an integer is zero-padded to its minimum digits, the sign in front") {
  CHECK_EQ(integer_text(7, 2), "07");
  CHECK_EQ(integer_text(-7, 3), "-007");
  CHECK_EQ(integer_text(0u, 4), "0000");
  CHECK_EQ(integer_text(12345, 2), "12345"); // more digits than the minimum
  CHECK_EQ(integer_text(std::int64_t{-9223372036854775807 - 1}, 20), "-09223372036854775808");
}

// An integer's text computed in constant evaluation, which takes the writer's own branch.
struct constant_text {
  char bytes[24]{};
  std::size_t size = 0;
};
constexpr constant_text constant_integer(std::int64_t value, std::size_t min_digits) {
  constant_text text;
  text.size = format_integer(value, text.bytes, min_digits);
  return text;
}

TEST_CASE("an integer formats the same in constant evaluation, padded and signed") {
  constexpr constant_text padded = constant_integer(-7, 3);
  constexpr constant_text plain = constant_integer(1234567890123, 1);
  CHECK_EQ(std::string_view(padded.bytes, padded.size), "-007");
  CHECK_EQ(std::string_view(plain.bytes, plain.size), "1234567890123");
}

TEST_CASE("an integer that does not fit writes nothing and returns 0") {
  char out[4] = {'x', 'x', 'x', 'x'};
  CHECK_EQ(format_integer(-1000, out), std::size_t{0}); // needs 5
  CHECK_EQ(format_integer(12, std::span<char>(out, 1)), std::size_t{0});
  CHECK_EQ(format_integer(1, out, 5), std::size_t{0});  // the padding does not fit
  CHECK_EQ(format_integer(-1, out, 4), std::size_t{0}); // the sign and padding do not
  CHECK_EQ(std::string_view(out, 4), "xxxx");
  CHECK_EQ(format_integer(-100, out), std::size_t{4}); // exactly the size
  CHECK_EQ(std::string_view(out, 4), "-100");
  CHECK_EQ(format_integer(0, std::span<char>()), std::size_t{0});
  // A minimum that would wrap the length with the sign added.
  CHECK_EQ(format_integer(-1, out, std::numeric_limits<std::size_t>::max()), std::size_t{0});
}

TEST_CASE("fixed doubles round to nearest, ties to even, as printf writes them") {
  CHECK_EQ(fixed(3.14159, 2), "3.14");
  CHECK_EQ(fixed(2.5, 0), "2"); // ties to even
  CHECK_EQ(fixed(3.5, 0), "4");
  CHECK_EQ(fixed(0.5, 0), "0");
  CHECK_EQ(fixed(1.5, 0), "2");
  CHECK_EQ(fixed(0.125, 2), "0.12");
  CHECK_EQ(fixed(0.375, 2), "0.38");
  CHECK_EQ(fixed(0.15, 1), "0.1"); // 0.1499999999999999944...: not a tie
  CHECK_EQ(fixed(0.05, 1), "0.1"); // 0.05000000000000000277...
  CHECK_EQ(fixed(9.995, 2), "9.99");
  CHECK_EQ(fixed(9.9999, 2), "10.00"); // the carry adds a digit
  CHECK_EQ(fixed(0.999, 0), "1");
  CHECK_EQ(fixed(1234.0, 3), "1234.000");
  CHECK_EQ(fixed(0.0, 2), "0.00");
  CHECK_EQ(fixed(0.0, 0), "0");
  CHECK_EQ(fixed(1e-7, 3), "0.000");   // far under the last place
  CHECK_EQ(fixed(0.0004, 3), "0.000"); // under half of it
  CHECK_EQ(fixed(0.0006, 3), "0.001"); // over half of it, the first digit past
  CHECK_EQ(fixed(-1.25, 1), "-1.2");
  CHECK_EQ(fixed(1e22, 1), "10000000000000000000000.0");
  CHECK_EQ(fixed(std::numeric_limits<double>::max(), 0),
           fixed_reference(std::numeric_limits<double>::max(), 0));
  CHECK_EQ(fixed(5e-324, max_fraction_digits), fixed_reference(5e-324, max_fraction_digits));
}

TEST_CASE("fixed doubles keep a negative sign and spell NaN and infinities as printf does") {
  CHECK_EQ(fixed(-0.0, 1), "-0.0");
  CHECK_EQ(fixed(-0.001, 2), "-0.00");
  CHECK_EQ(fixed(-1e-300, 0), "-0");
  CHECK_EQ(fixed(std::numeric_limits<double>::infinity(), 2), "inf");
  CHECK_EQ(fixed(-std::numeric_limits<double>::infinity(), 2), "-inf");
  CHECK_EQ(fixed(std::numeric_limits<double>::quiet_NaN(), 2), "nan");
  CHECK_EQ(fixed(-std::numeric_limits<double>::quiet_NaN(), 2), "-nan");
  CHECK_EQ(fixed(-std::numeric_limits<double>::quiet_NaN(), 2),
           fixed_reference(-std::numeric_limits<double>::quiet_NaN(), 2));
}

TEST_CASE("a fixed double that does not fit writes nothing and returns 0") {
  char out[5] = {'x', 'x', 'x', 'x', 'x'};
  CHECK_EQ(format_fixed(12.345, 2, out), std::size_t{5}); // exactly the size
  CHECK_EQ(std::string_view(out, 5), "12.35");
  out[0] = 'x';
  CHECK_EQ(format_fixed(-12.345, 2, out), std::size_t{0}); // needs 6
  CHECK_EQ(format_fixed(99.996, 2, out), std::size_t{0});  // rounds up to "100.00"
  CHECK_EQ(format_fixed(1.0, 4, out), std::size_t{0});     // needs 6
  CHECK_EQ(format_fixed(-std::numeric_limits<double>::infinity(), 0, std::span<char>(out, 3)),
           std::size_t{0});
  CHECK_EQ(out[0], 'x');
}

TEST_CASE("fraction digits outside 0 to max_fraction_digits, and a NaN written shortest, panic") {
  // Through a volatile pointer, so the compiler cannot see the precondition fail.
  std::size_t (*volatile fixed_of)(double, int, std::span<char>) = format_fixed;
  std::size_t (*volatile shortest_of)(double, std::span<char, max_double_chars>) = format_double;
  CHECK(panics([fixed_of] {
    char out[8];
    (void)fixed_of(1.0, -1, std::span<char>(out));
  }));
  CHECK(panics([fixed_of] {
    std::vector<char> out(max_fixed_chars(max_fraction_digits + 1));
    (void)fixed_of(1.0, max_fraction_digits + 1, out);
  }));
  CHECK(!panics([fixed_of] {
    std::vector<char> out(max_fixed_chars(max_fraction_digits));
    (void)fixed_of(1.0, max_fraction_digits, out);
  }));
  CHECK(panics([shortest_of] {
    char out[max_double_chars];
    (void)shortest_of(std::numeric_limits<double>::quiet_NaN(),
                      std::span<char, max_double_chars>(out));
  }));
}

TEST_CASE("random doubles are written fixed as printf writes them") {
  splitmix rng{5};
  int mismatches = 0;
  for (int i = 0; i < 40'000; ++i) {
    std::uint64_t bits = rng.next();
    if (i % 3 == 1) // magnitudes near 1, where fraction digits matter
      bits =
          (bits & 0x800fffffffffffffu) | (static_cast<std::uint64_t>(1023 + (i % 80) - 40) << 52);
    const double v = std::bit_cast<double>(bits);
    if (!(v - v == 0))
      continue;
    const int digits = static_cast<int>(rng.next() % 25);
    if (fixed(v, digits) != fixed_reference(v, digits) && ++mismatches <= 5)
      CHECK_EQ(fixed(v, digits), fixed_reference(v, digits));
  }
  CHECK_EQ(mismatches, 0);
}

TEST_CASE("decimal ties at every place round to even, as printf rounds them") {
  // k / 2^n has an exact decimal expansion ending in 5: rounding it one place short is
  // a true tie.
  int mismatches = 0;
  for (int n = 1; n <= 20; ++n) {
    for (int k = 1; k < 64; k += 2) {
      const double v = std::ldexp(static_cast<double>(k), -n);
      if (fixed(v, n - 1) != fixed_reference(v, n - 1) && ++mismatches <= 5)
        CHECK_EQ(fixed(v, n - 1), fixed_reference(v, n - 1));
    }
  }
  CHECK_EQ(mismatches, 0);
}
