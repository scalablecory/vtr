// The kernel helpers and the seam iterator on a small kernel (testing/lines.hpp, CR LF
// lines) over 4 KiB of 64-byte lines: whole, and cut in two at an offset that steps through
// the text, one per iteration, so a run's mean is the mean over the offsets; and the
// byte-class scan alone. A mail of the same size by the guide's parser with a `step`, and by
// a loop with a state for each byte. The HTTP/1.1 request head's kernel is measured by http's
// http_bench.
#include "../examples/mail_text.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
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

std::string make_mail() {
  std::string lines;
  while (lines.size() < 4096)
    lines += "a line of some sixty characters, as most mails have them, more\r\n..dot\r\n";
  return lines + ".\r\n";
}
const std::string mail = make_mail();

// examples/mail_text.hpp as people write it: what came last, kept from byte to byte, so a
// piece may end anywhere.
class by_hand {
public:
  parse::status read(std::string_view piece, auto&& print) {
    std::size_t from = 0; // of the text not yet handed out
    const auto hand_out = [&](std::size_t to) {
      if (to != from)
        print(std::string_view(piece.substr(from, to - from)));
    };
    for (std::size_t i = 0; i < piece.size(); ++i) {
      const char byte = piece[i];
      switch (last_) {
      case after::word:
        if (byte == '\n')
          return parse::status::failed;
        if (byte == '\r') {
          hand_out(i);
          last_ = after::cr;
        }
        break;
      case after::cr:
        if (byte != '\n')
          return parse::status::failed;
        print(std::string_view("\n"));
        from = i + 1;
        last_ = after::line;
        break;
      case after::line:
        from = i;
        if (byte == '\n')
          return parse::status::failed;
        if (byte == '.')
          from = i + 1;
        last_ = byte == '.' ? after::dot : byte == '\r' ? after::cr : after::word;
        break;
      case after::dot:
        if (byte == '\n')
          return parse::status::failed;
        last_ = byte == '\r' ? after::dot_cr : after::word;
        break;
      case after::dot_cr:
        return byte == '\n' ? parse::status::done : parse::status::failed;
      }
    }
    if (last_ == after::word)
      hand_out(piece.size());
    return parse::status::need_more;
  }

private:
  enum class after : unsigned char { word, cr, line, dot, dot_cr };
  after last_ = after::line;
};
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

BENCHMARK("parse: a mail of 4 KiB by steps, whole", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t bytes = 0;
    auto count = [&](std::span<const char> part) { bytes += part.size(); };
    bench::do_not_optimize(parse::run(mail_text{}, mail, count));
    bench::do_not_optimize(bytes);
  }
}

BENCHMARK("parse: a mail of 4 KiB by steps, split at a moving offset", n) {
  const std::string_view all = mail;
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t cut = i * 61 % (all.size() + 1);
    const std::span<const char> buffers[] = {all.substr(0, cut), all.substr(cut)};
    std::size_t bytes = 0;
    auto count = [&](std::span<const char> part) { bytes += part.size(); };
    bench::do_not_optimize(parse::run(mail_text{}, buffers, count));
    bench::do_not_optimize(bytes);
  }
}

BENCHMARK("hand-written: a mail of 4 KiB, a state for each byte", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t bytes = 0;
    by_hand reader;
    bench::do_not_optimize(
        reader.read(mail, [&](std::span<const char> part) { bytes += part.size(); }));
    bench::do_not_optimize(bytes);
  }
}

BENCHMARK("parse: find a field value's end, 4 KiB", n) {
  const std::string value(4096, 'v');
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(
        parse::find<parse::not_field_value>(value.data(), value.data() + value.size()));
}

VTR_BENCH_MAIN
