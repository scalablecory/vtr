// TechEmpower's seven tests as techempower.md has them, each a scenario of one call. The table
// `world` changes in a run, so of its rows the form and the range of each number are checked.
#include "scenario.hpp"

#include <array>
#include <bitset>
#include <string>
#include <utility>

namespace load {
namespace {

constexpr std::uint32_t rows = 10'000; // of `world`, whose numbers go up to that too

enum class test : std::uint8_t { plaintext, json, db, queries, updates, cached, fortunes };

class web_test final : public scenario {
public:
  web_test(test which, std::string_view path, std::uint32_t count)
      : which_(which), count_(count), path_(path), name_("GET " + path_), names_{name_} {}

  [[nodiscard]] std::span<const std::string_view> calls() const noexcept override { return names_; }
  [[nodiscard]] call next(draws&, bool) noexcept override { return {}; }
  [[nodiscard]] call one_of(std::size_t, draws&) noexcept override { return {}; }
  void write(const call&, request_text& out) const override {
    out.method = "GET";
    out.path = path_;
    out.token.clear();
    out.body.clear();
  }
  [[nodiscard]] std::uint16_t right_status(const call&) const noexcept override { return 200; }
  // An update answers with new numbers each time, and may be sent twice as any GET.
  [[nodiscard]] bool acts(const call&) const noexcept override { return false; }

  [[nodiscard]] bool is_right(const call&, std::string_view content) const override {
    switch (which_) {
    case test::plaintext:
      return content == "Hello, World!";
    case test::json:
      return content == "{\"message\":\"Hello, World!\"}";
    case test::fortunes:
      return is_page(content);
    default:
      return are_rows(content);
    }
  }

private:
  [[nodiscard]] bool are_rows(std::string_view content) const {
    content_check in(content);
    std::bitset<rows> seen;
    const bool list = which_ != test::db;
    in.is(list ? "[" : "");
    for (std::uint32_t i = 0; i < count_ && in.good(); ++i) {
      const std::uint64_t id = in.is(i == 0 ? "{\"id\":" : ",{\"id\":").number();
      const std::uint64_t number = in.is(",\"randomNumber\":").number();
      in.is("}");
      in.need(id - 1 < rows && number - 1 < rows);
      if (which_ == test::updates && in.good()) { // these are all different
        in.need(!seen[id - 1]);
        seen.set(id - 1);
      }
    }
    return in.is(list ? "]" : "").whole();
  }
  // The rows' texts are the conformance test's: a platform escapes them in its own way.
  [[nodiscard]] static bool is_page(std::string_view content) {
    // By the bytes of their messages, the one that is made in the request (0) among them.
    constexpr std::array<std::uint32_t, 13> order = {11, 4, 5, 2, 8, 0, 3, 7, 10, 6, 9, 1, 12};
    content_check in(content);
    in.is("<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table>"
          "<tr><th>id</th><th>message</th></tr>");
    for (const std::uint32_t each : order) {
      in.is("<tr><td>").is(each).is("</td><td>");
      in.some_until('<');
      in.is("</td></tr>");
    }
    return in.is("</table></body></html>").whole();
  }

  test which_;
  std::uint32_t count_;
  std::string path_;
  std::string name_;
  std::array<std::string_view, 1> names_;
};

} // namespace

std::unique_ptr<scenario> make_web_test(std::string_view name, std::uint32_t count) {
  struct entry {
    std::string_view name;
    test which;
    std::string_view path;
    bool counts = false;
  };
  constexpr std::array<entry, 7> all = {{
      {"plaintext", test::plaintext, "/plaintext"},
      {"json", test::json, "/json"},
      {"db", test::db, "/db"},
      {"queries", test::queries, "/queries?queries=", true},
      {"updates", test::updates, "/updates?queries=", true},
      {"cached-queries", test::cached, "/cached-queries?count=", true},
      {"fortunes", test::fortunes, "/fortunes"},
  }};
  for (const entry& each : all)
    if (each.name == name)
      return std::make_unique<web_test>(
          each.which, std::string(each.path) + (each.counts ? std::to_string(count) : ""),
          each.counts ? count : 1);
  return nullptr;
}

} // namespace load
