#include "scenario.hpp"

#include <array>
#include <chrono>

namespace load {

std::int64_t content_check::time() noexcept {
  constexpr std::string_view form = "\"0000-00-00T00:00:00Z\"";
  std::size_t at = 0;
  const std::string_view text = bytes(form.size(), [&](char c) {
    const char wanted = form[at++];
    return wanted == '0' ? c >= '0' && c <= '9' : c == wanted;
  });
  if (text.empty())
    return 0;
  const auto part = [&](std::size_t from, std::size_t size) {
    int out = 0;
    for (const char c : text.substr(from, size))
      out = out * 10 + (c - '0');
    return out;
  };
  const std::chrono::year_month_day day(std::chrono::year(part(1, 4)),
                                        std::chrono::month(static_cast<unsigned>(part(6, 2))),
                                        std::chrono::day(static_cast<unsigned>(part(9, 2))));
  const int hour = part(12, 2);
  const int minute = part(15, 2);
  const int second = part(18, 2);
  need(day.ok() && hour < 24 && minute < 60 && second < 60);
  if (!good_)
    return 0;
  const std::int64_t days = std::chrono::sys_days(day).time_since_epoch().count();
  return ((days * 24 + hour) * 60 + minute) * 60 + second;
}

std::span<const scenario_line> scenarios() noexcept {
  static constexpr std::array<scenario_line, 17> all = {{
      {"browse", "the shop as people use it: 40 % lists of products, 30 % a product, 5 % orders", 0,
       true},
      {"browse-login", "the same, with a sign-in in every 1,000 requests", 0, true},
      {"login", "POST /login alone, most of which is the password's hash", 0, true},
      {"logout", "POST /logout alone, each of a session of its own", 0, true},
      {"me", "GET /me alone, for which the token is enough", 0, true},
      {"products", "GET /products alone, 20 to a page", 0, true},
      {"product", "GET /products/{id} alone", 0, true},
      {"buy", "POST /orders alone, three products each", 0, true},
      {"orders", "GET /orders alone, a customer's newest 20", 0, true},
      {"order", "GET /orders/{id} alone", 0, true},
      {"plaintext", "TechEmpower's test: a short text", 0, false},
      {"json", "TechEmpower's test: an object as JSON", 0, false},
      {"db", "TechEmpower's test: one row of the database", 0, false, true},
      {"queries", "TechEmpower's test: --count rows, each a query (20)", 20, false, true},
      {"updates", "TechEmpower's test: --count rows, read and written (20)", 20, false, true},
      {"cached-queries", "TechEmpower's test: --count rows from a cache (100)", 100, false},
      {"fortunes", "TechEmpower's test: a page from a template", 0, false, true},
  }};
  return all;
}

const scenario_line* find_scenario(std::string_view name) noexcept {
  for (const scenario_line& each : scenarios())
    if (each.name == name)
      return &each;
  return nullptr;
}

std::unique_ptr<scenario> make_scenario(const scenario_choice& what, cold_line* cold) {
  const scenario_line* const line = find_scenario(what.name);
  if (line == nullptr)
    return nullptr;
  return line->shop ? make_shop(what.name, cold)
                    : make_web_test(what.name, what.count != 0 ? what.count : line->usual_count);
}

} // namespace load
