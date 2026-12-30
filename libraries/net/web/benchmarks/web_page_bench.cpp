// A page made from pieces (page.hpp) against the same page written by hand: a table of twelve
// rows with a number and a text each, in which one text is escaped. By hand is what a careful
// author writes: the literals, a function for digits, a function that escapes. The bytes have to
// be the same, which is looked at before the clock runs.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/page.hpp>

namespace web = vtr::web;
namespace http = vtr::http;

namespace {

struct fortune {
  std::int32_t id;
  std::string_view message;
};
const std::vector<fortune>& fortunes() {
  static const std::vector<fortune> all{
      {11, "<script>alert(\"This should not be displayed in a browser alert box.\");</script>"},
      {4, "A bad random number generator: 1, 1, 1, 1, 1, 4.33e+67, 1, 1, 1"},
      {5, "A computer program does what you tell it to do, not what you want it to do."},
      {2, "A computer scientist is someone who fixes things that aren't broken."},
      {8, "A list is only as strong as its weakest link."},
      {0, "Additional fortune added at request time."},
      {3, "After enough decimal places, nobody gives a damn."},
      {7, "Any program that runs right is obsolete."},
      {10, "Computers make very fast, very accurate mistakes."},
      {6, "Emacs is a nice operating system, but I prefer UNIX."},
      {9, "Feature: A bug with seniority."},
      {1, "fortune: No such file or directory"}};
  return all;
}

[[gnu::noinline]] void by_pieces(http::response& answer) {
  web::page out(answer);
  out.add<"<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table>"
          "<tr><th>id</th><th>message</th></tr>">();
  for (const fortune& each : fortunes())
    out.add<"<tr><td>{id}</td><td>{message}</td></tr>">(each);
  out.add<"</table></body></html>">();
  out.finish();
}

[[gnu::noinline]] void escape(http::response& answer, std::string_view text) {
  while (true) {
    const std::size_t at = text.find_first_of("&<>\"'");
    (void)answer.write(text.substr(0, at));
    if (at == std::string_view::npos)
      return;
    const char c = text[at];
    (void)answer.write(c == '&'   ? "&amp;"
                       : c == '<' ? "&lt;"
                       : c == '>' ? "&gt;"
                       : c == '"' ? "&quot;"
                                  : "&#39;");
    text.remove_prefix(at + 1);
  }
}
[[gnu::noinline]] void by_hand(http::response& answer) {
  (void)answer.write("<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table>"
                     "<tr><th>id</th><th>message</th></tr>");
  for (const fortune& each : fortunes()) {
    (void)answer.write("<tr><td>");
    char digits[12];
    const auto end = std::to_chars(digits, digits + sizeof digits, each.id).ptr;
    (void)answer.write(std::string_view(digits, end));
    (void)answer.write("</td><td>");
    escape(answer, each.message);
    (void)answer.write("</td></tr>");
  }
  (void)answer.write("</table></body></html>");
  answer.content_type = "text/html; charset=utf-8";
}

struct buffers {
  std::vector<std::byte> memory{vtr::buffer_pool::memory_required(8192, 1)};
  vtr::buffer_pool pool{memory, 8192, 1};
};
template <class Make>
std::string run(Make make, bool keep) {
  static buffers of;
  vtr::lease buffer = of.pool.try_acquire(http::response::header_room);
  http::response answer(buffer);
  make(answer);
  vtr::bench::do_not_optimize(answer.body_size());
  if (!keep)
    return {};
  const auto bytes = buffer.bytes();
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[maybe_unused]] const bool agree = [] {
  const std::string a = run(by_pieces, true), b = run(by_hand, true);
  if (a != b || a.size() < 1000) {
    std::fprintf(stderr, "by pieces: %s\nby hand: %s\n", a.c_str(), b.c_str());
    std::abort();
  }
  return true;
}();

} // namespace

BENCHMARK("web: a page of twelve rows from pieces (ns per page)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    (void)run(by_pieces, false);
}

BENCHMARK("web: the same page by hand (ns per page)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    (void)run(by_hand, false);
}

VTR_BENCH_MAIN
