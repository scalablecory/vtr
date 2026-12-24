// What a JSON API pays: reading a body of 1,000 hello-web items (an 89 KB document) token by
// token, with and without decoding its strings and converting its numbers; writing the
// same document; and a body of numbers on the slow (decimal) path. One number each way
// is `charconv_bench`'s.
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/writer.hpp>

using namespace vtr::json;

namespace {

constexpr int item_count = 1000;

// The smoke run (ctest, -O0 in the standalone build, possibly under a sanitizer) only
// proves the cases run: 10 passes over the document instead of 1000. Measured runs and the
// document's size are unchanged.
std::uint64_t iterations(std::uint64_t n) {
  return vtr::bench::smoke() ? std::min<std::uint64_t>(n, 10) : n;
}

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
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i) {
    reader r(text);
    std::size_t tokens = 0;
    while (r.next() != token::end && r.current() != token::error)
      ++tokens;
    vtr::bench::do_not_optimize(tokens);
  }
}

BENCHMARK("json: read 1000 items, decoding strings and converting numbers", n) {
  const std::string& text = document();
  char scratch[64];
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i) {
    reader r(text);
    double sum = 0;
    for (token t = r.next(); t != token::end && t != token::error; t = r.next()) {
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
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i) {
    writer w{buffer_sink{buf}};
    write_items(w);
    vtr::bench::do_not_optimize(buf);
  }
}

BENCHMARK("json: read a 64 KiB body of 8e307, converting every number", n) {
  static const std::string body = [] {
    std::string text = "[8e307";
    while (text.size() + 7 < 65536)
      text += ",8e307";
    return text + "]";
  }();
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i) {
    reader r(body);
    double sum = 0;
    for (token t = r.next(); t != token::end && t != token::error; t = r.next())
      if (t == token::number)
        sum += *to_double(r.text());
    vtr::bench::do_not_optimize(sum);
  }
}

VTR_BENCH_MAIN
