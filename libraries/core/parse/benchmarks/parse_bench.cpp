// The kernel helpers and the seam iterator on a small kernel (testing/lines.hpp, CR LF
// lines) over 4 KiB of 64-byte lines: whole, and cut in two at an offset that steps through
// the text, one per iteration, so a run's mean is the mean over the offsets; and the
// byte-class scan alone. The HTTP/1.1 request head's kernel is measured by http's
// http_bench.
#include <cstdint>
#include <span>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/lines.hpp>

using namespace vtr;

namespace {
std::string make_lines() {
  std::string text;
  while (text.size() < 4096)
    text += std::string(62, 'x') + "\r\n";
  return text;
}
const std::string text = make_lines();
} // namespace

BENCHMARK("parse: CR LF lines, 4 KiB whole", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    parse::testing::line_kernel kernel;
    parse::testing::line_counter sink;
    const char* pos = text.data();
    bench::do_not_optimize(kernel.run(pos, text.data() + text.size(), sink));
    bench::do_not_optimize(sink.lines);
  }
}

BENCHMARK("parse: CR LF lines, 4 KiB split at a moving offset", n) {
  const std::size_t size = text.size();
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t cut = i * 61 % (size + 1);
    const std::span<const char> buffers[] = {{text.data(), cut}, {text.data() + cut, size - cut}};
    parse::testing::line_kernel kernel;
    parse::testing::line_counter sink;
    parse::position at;
    bench::do_not_optimize(parse::run_segments(kernel, buffers, sink, at));
    bench::do_not_optimize(sink.lines);
  }
}

BENCHMARK("parse: find a field value's end, 4 KiB", n) {
  const std::string value(4096, 'v');
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(
        parse::find<parse::not_field_value>(value.data(), value.data() + value.size()));
}

VTR_BENCH_MAIN
