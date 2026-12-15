// What one conversion costs, each way, on the short path and the exact (decimal) path,
// beside the hosted libstdc++ std::from_chars / std::to_chars (and glibc's strtod) on the
// same input: those are not in an image, which is why this library exists.
#include <charconv>
#include <cstdint>
#include <cstdlib>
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

BENCHMARK("charconv: to_double \"0.12345678901234567890\" (exact path)", n) {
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

BENCHMARK("charconv: to_double \"2.2250738585072011e-308\" (exact path, smallest normal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("2.2250738585072011e-308")));
}

BENCHMARK("std: from_chars<double> \"2.2250738585072011e-308\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("2.2250738585072011e-308")));
}

BENCHMARK("charconv: to_double \"8e307\" (exact path, near the top)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("8e307")));
}

BENCHMARK("std: from_chars<double> \"8e307\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std_read<double>(opaque("8e307")));
}

BENCHMARK("charconv: to_double \"1e-323\" (exact path, subnormal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double(opaque("1e-323")));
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
