// What a JSON API pays: reading a body of 1,000 hello-web items (an 89 KB document) token by
// token, with and without decoding its strings and converting its numbers; writing the
// same document; and one number each way, on the short path and the exact (decimal)
// path, beside libstdc++'s std::to_chars and glibc's strtod for scale.
#include <charconv>
#include <cstdlib>
#include <string>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/writer.hpp>

using namespace vtr::json;

namespace {

constexpr int item_count = 1000;

// The document: an array of item_count objects like hello-web's item.
void write_items(writer& w) {
  w.begin_array();
  for (int i = 0; i < item_count; ++i) {
    w.begin_object();
    w.key("id");
    w.value(i);
    w.key("name");
    w.value("an item with a name");
    w.key("price");
    w.value(i + 0.25);
    w.key("tags");
    w.begin_array();
    w.value("new");
    w.value("sale\n");
    w.end_array();
    w.key("ok");
    w.value(i % 2 == 0);
    w.end_object();
  }
  w.end_array();
}

const std::string& document() {
  static const std::string text = [] {
    std::string buf(item_count * 128, '\0');
    writer w{buffer_sink{buf}};
    write_items(w);
    buf.resize(w.out().size());
    return buf;
  }();
  return text;
}

} // namespace

BENCHMARK("json: read 1000 items, tokens only (89 KB)", n) {
  const std::string& text = document();
  for (std::uint64_t i = 0; i < n; ++i) {
    reader r(text);
    std::size_t tokens = 0;
    while (r.next() != token::end)
      ++tokens;
    vtr::bench::do_not_optimize(tokens);
  }
}

BENCHMARK("json: read 1000 items, decoding strings and converting numbers", n) {
  const std::string& text = document();
  char scratch[64];
  for (std::uint64_t i = 0; i < n; ++i) {
    reader r(text);
    double sum = 0;
    for (token t = r.next(); t != token::end; t = r.next()) {
      if (t == token::string)
        vtr::bench::do_not_optimize(r.string_value(scratch));
      else if (t == token::number)
        sum += *to_double(r.text());
    }
    vtr::bench::do_not_optimize(sum);
  }
}

BENCHMARK("json: write 1000 items (89 KB)", n) {
  std::vector<char> buf(item_count * 128);
  for (std::uint64_t i = 0; i < n; ++i) {
    writer w{buffer_sink{buf}};
    write_items(w);
    vtr::bench::do_not_optimize(buf);
  }
}

BENCHMARK("json: to_integer<int64_t> \"1234567\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_integer<std::int64_t>("1234567"));
}

BENCHMARK("json: to_double \"12.25\" (short path)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double("12.25"));
}

BENCHMARK("json: to_double \"0.12345678901234567890\" (exact path)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double("0.12345678901234567890"));
}

BENCHMARK("json: to_double \"2.2250738585072011e-308\" (exact path, smallest normal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double("2.2250738585072011e-308"));
}

BENCHMARK("json: to_double \"8e307\" (exact path, near the top)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double("8e307"));
}

BENCHMARK("json: to_double \"1e-323\" (exact path, subnormal)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(to_double("1e-323"));
}

BENCHMARK("json: read a 64 KiB body of 8e307, converting every number", n) {
  static const std::string body = [] {
    std::string text = "[8e307";
    while (text.size() + 7 < 65536)
      text += ",8e307";
    return text + "]";
  }();
  for (std::uint64_t i = 0; i < n; ++i) {
    reader r(body);
    double sum = 0;
    for (token t = r.next(); t != token::end; t = r.next())
      if (t == token::number)
        sum += *to_double(r.text());
    vtr::bench::do_not_optimize(sum);
  }
}

BENCHMARK("reference: strtod \"0.12345678901234567890\"", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(std::strtod("0.12345678901234567890", nullptr));
}

BENCHMARK("json: format_double 1234.0 (whole number)", n) {
  char out[max_double_chars];
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(1234.0, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("json: format_double 12.25", n) {
  char out[max_double_chars];
  volatile double v = 12.25;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("json: format_double 0.1", n) {
  char out[max_double_chars];
  volatile double v = 0.1;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("json: format_double 1.7976931348623157e308 (largest)", n) {
  char out[max_double_chars];
  volatile double v = 1.7976931348623157e308;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("json: format_double 4.9406564584124654e-324 (smallest)", n) {
  char out[max_double_chars];
  volatile double v = 4.9406564584124654e-324;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(format_double(v, out));
    vtr::bench::clobber();
  }
}

BENCHMARK("reference: std::to_chars 0.1", n) {
  char out[32];
  volatile double v = 0.1;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(std::to_chars(out, out + sizeof out, v));
    vtr::bench::clobber();
  }
}

VTR_BENCH_MAIN
