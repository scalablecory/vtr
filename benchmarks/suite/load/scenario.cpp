#include "scenario.hpp"

#include <array>

namespace load {

void content_check::time() noexcept {
  constexpr std::string_view form = "\"0000-00-00T00:00:00Z\"";
  for (std::size_t i = 0; i < form.size(); ++i)
    (void)bytes(1, [&](char c) { return form[i] == '0' ? c >= '0' && c <= '9' : c == form[i]; });
}

std::span<const scenario_line> scenarios() noexcept {
  static constexpr std::array<scenario_line, 17> all = {{
      {"browse", "the shop as people use it: 40 % lists of products, 30 % a product, 5 % orders", 0,
       true, true},
      {"browse-login", "the same, with a sign-in in every 1,000 requests", 0, true, true},
      {"login", "POST /login alone, most of which is the password's hash", 0, true, false},
      {"logout", "POST /logout alone, each of a session of its own", 0, true, true},
      {"me", "GET /me alone, for which the token is enough", 0, true, true},
      {"products", "GET /products alone, 20 to a page", 0, true, true},
      {"product", "GET /products/{id} alone", 0, true, true},
      {"buy", "POST /orders alone, three products each", 0, true, true},
      {"orders", "GET /orders alone, a customer's newest 20", 0, true, true},
      {"order", "GET /orders/{id} alone", 0, true, true},
      {"plaintext", "TechEmpower's test: a short text", 0, false, false},
      {"json", "TechEmpower's test: an object as JSON", 0, false, false},
      {"db", "TechEmpower's test: one row of the database", 0, false, false},
      {"queries", "TechEmpower's test: --count rows, each a query (20)", 20, false, false},
      {"updates", "TechEmpower's test: --count rows, read and written (20)", 20, false, false},
      {"cached-queries", "TechEmpower's test: --count rows from a cache (100)", 100, false, false},
      {"fortunes", "TechEmpower's test: a page from a template", 0, false, false},
  }};
  return all;
}

const scenario_line* find_scenario(std::string_view name) noexcept {
  for (const scenario_line& each : scenarios())
    if (each.name == name)
      return &each;
  return nullptr;
}

std::unique_ptr<scenario> make_scenario(const scenario_choice& what) {
  const scenario_line* const line = find_scenario(what.name);
  if (line == nullptr)
    return nullptr;
  return line->shop ? make_shop(what.name, what.cold_from)
                    : make_web_test(what.name, what.count != 0 ? what.count : line->usual_count);
}

} // namespace load
