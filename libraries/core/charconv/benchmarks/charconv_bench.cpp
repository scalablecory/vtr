// What one conversion costs, each way, on the short path and the exact (decimal) path,
// beside the hosted libstdc++ std::from_chars / std::to_chars (and glibc's strtod) on the
// same input: those are not in an image, which is why this library exists.
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>

using namespace vtr::charconv;

namespace {

// std::from_chars on a whole text, for scale.
template <class T>
T std_read(std::string_view text) {
  T value{};
  std::from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

// A text the compiler cannot see through.
std::string_view opaque(std::string_view text) {
  const char* volatile data = text.data();
  return {data, text.size()};
}

// The exact digits of `value` >= 0, the point removed, and how many are integer digits.
std::string exact_digits(double value, std::size_t& out_integer_digits) {
  std::string text(max_fixed_chars(max_fraction_digits), '\0');
  text.resize(format_fixed(value, max_fraction_digits, text));
  out_integer_digits = text.find('.');
  text.erase(out_integer_digits, 1);
  return text;
}

// The midpoint between doubles `low` < `high` (both >= 0), exactly, as scientific text
// with `digits` significant digits (zeros appended): a tie to_double must read twice, the
// second time at all 800 digits.
std::string midpoint_text(double low, double high, std::size_t digits) {
  std::size_t low_integer = 0;
  std::size_t high_integer = 0;
  std::string a = exact_digits(low, low_integer);
  const std::string b = exact_digits(high, high_integer);
  a.insert(0, high_integer - low_integer, '0');
  std::string sum(b.size() + 1, '0'); // a + b, one digit wider for the carry
  int carry = 0;
  for (std::size_t i = b.size(); i-- > 0;) {
    const int d = (a[i] - '0') + (b[i] - '0') + carry;
    sum[i + 1] = static_cast<char>('0' + d % 10);
    carry = d / 10;
  }
  sum[0] = static_cast<char>('0' + carry);
  std::string half; // sum / 2, one digit longer for an odd sum's .5
  int rest = 0;
  for (const char c : sum + "0") {
    const int d = rest * 10 + (c - '0');
    half += static_cast<char>('0' + d / 2);
    rest = d % 2;
  }
  const std::size_t first = half.find_first_not_of('0');
  const long exponent = static_cast<long>(high_integer + 1) - static_cast<long>(first) - 1;
  std::string significant = half.substr(first);
  significant.erase(significant.find_last_not_of('0') + 1);
  significant.resize(digits, '0');
  return significant.substr(0, 1) + "." + significant.substr(1) + "e" + std::to_string(exponent);
}

const double least_subnormal = std::numeric_limits<double>::denorm_min();
const double least_normal = std::numeric_limits<double>::min();
const double largest = std::numeric_limits<double>::max();
const std::string tie_least_subnormal = midpoint_text(0.0, least_subnormal, 799);
const std::string tie_least_normal =
    midpoint_text(least_normal, std::nextafter(least_normal, 1.0), 799);
const std::string middle_least_normal =
    midpoint_text(least_normal, std::nextafter(least_normal, 1.0), 20);
const std::string tie_largest = midpoint_text(std::nextafter(largest, 0.0), largest, 799);

} // namespace

BENCHMARK("charconv: to_integer<int64_t> \"1234567\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_integer<std::int64_t>(opaque("1234567")));
}

BENCHMARK("std: from_chars<int64_t> \"1234567\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<std::int64_t>(opaque("1234567")));
}

BENCHMARK("charconv: to_double \"12.25\" (short path)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("12.25")));
}

BENCHMARK("std: from_chars<double> \"12.25\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("12.25")));
}

BENCHMARK("charconv: to_double \"0.12345678901234567890\" (20 digits)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("0.12345678901234567890")));
}

BENCHMARK("std: from_chars<double> \"0.12345678901234567890\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("0.12345678901234567890")));
}

BENCHMARK("glibc: strtod \"0.12345678901234567890\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std::strtod(opaque("0.12345678901234567890").data(), nullptr));
}

BENCHMARK("charconv: to_double \"2.2250738585072011e-308\" (largest subnormal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("2.2250738585072011e-308")));
}

BENCHMARK("std: from_chars<double> \"2.2250738585072011e-308\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("2.2250738585072011e-308")));
}

BENCHMARK("charconv: to_double \"8e307\" (near the top)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("8e307")));
}

BENCHMARK("std: from_chars<double> \"8e307\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("8e307")));
}

BENCHMARK("charconv: to_double \"1e-323\" (subnormal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("1e-323")));
}

// The slowest text for its length: the middle between two doubles at the small end of the
// range, cut to one digit more than the 19 that fit in 64 bits, so the decimal decides.
BENCHMARK("charconv: to_double 20 digits of the middle above the least normal (decimal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque(middle_least_normal)));
}

// The slowest texts of all: a tie between doubles at the ends of the range, in 799
// significant digits (804 or 805 bytes), which the first 60-digit attempt cannot decide.
BENCHMARK("charconv: to_double tie at the least subnormal, 805 bytes (read twice)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque(tie_least_subnormal)));
}

BENCHMARK("charconv: to_double tie at the least normal, 805 bytes (read twice)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque(tie_least_normal)));
}

BENCHMARK("charconv: to_double tie below the largest, 804 bytes (read twice)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque(tie_largest)));
}

BENCHMARK("std: from_chars<double> tie at the least normal, 805 bytes", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque(tie_least_normal)));
}

BENCHMARK("charconv: format_double 1234.0 (whole number)", n) {
  char out[max_double_chars];
  volatile double v = 1234.0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_double 12.25", n) {
  char out[max_double_chars];
  volatile double v = 12.25;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_double 0.1", n) {
  char out[max_double_chars];
  volatile double v = 0.1;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("std: to_chars 0.1", n) {
  char out[32];
  volatile double v = 0.1;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(std::to_chars(out, out + sizeof out, v));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_double 1.7976931348623157e308 (largest)", n) {
  char out[max_double_chars];
  volatile double v = 1.7976931348623157e308;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("std: to_chars 1.7976931348623157e308", n) {
  char out[32];
  volatile double v = 1.7976931348623157e308;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(std::to_chars(out, out + sizeof out, v));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_double 4.9406564584124654e-324 (smallest)", n) {
  char out[max_double_chars];
  volatile double v = 4.9406564584124654e-324;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_integer<int64_t> -1234567", n) {
  char out[max_integer_chars<std::int64_t>];
  volatile std::int64_t v = -1234567;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_integer(static_cast<std::int64_t>(v), out));
    vtr::bench::clobber();
  }
}

BENCHMARK("std: to_chars<int64_t> -1234567", n) {
  char out[32];
  volatile std::int64_t v = -1234567;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(std::to_chars(out, out + sizeof out, static_cast<std::int64_t>(v)));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: format_fixed 1234.5678 with 3 digits", n) {
  char out[max_fixed_chars(3)];
  volatile double v = 1234.5678;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_fixed(v, 3, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("charconv: fixed 1234.5678 with 3 digits (a text)", n) {
  volatile double v = 1234.5678;
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(fixed(v, 3).size());
}

BENCHMARK("charconv: fixed 1.7976931348623157e308 (15 digits)", n) {
  volatile double v = 1.7976931348623157e308;
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(fixed(v, 3).size());
}

BENCHMARK("charconv: digits -1234567 (a text)", n) {
  volatile std::int64_t v = -1234567;
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(digits(static_cast<std::int64_t>(v)).size());
}

BENCHMARK("charconv: to_float \"0.1\" (short path)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_float(opaque("0.1")));
}

BENCHMARK("std: from_chars<float> \"0.1\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<float>(opaque("0.1")));
}

BENCHMARK("charconv: to_float \"3.4028235e38\" (largest)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_float(opaque("3.4028235e38")));
}

BENCHMARK("charconv: format_float 0.1f", n) {
  char out[max_float_chars];
  volatile float v = 0.1f;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_float(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("std: to_chars 0.1f", n) {
  char out[32];
  volatile float v = 0.1f;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(std::to_chars(out, out + sizeof out, v));
    vtr::bench::clobber();
  }
}

BENCHMARK("std: to_chars fixed 1234.5678 with 3 digits", n) {
  char out[32];
  volatile double v = 1234.5678;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(
        std::to_chars(out, out + sizeof out, v, std::chars_format::fixed, 3));
    vtr::bench::clobber();
  }
}

VTR_BENCH_MAIN
