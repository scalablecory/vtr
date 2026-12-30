// A shop in memory for tests: it answers the calls of contract.md and techempower.md from the text
// of a request alone, in the plainest way, with the formulas of data.sql written a second time.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../scenario.hpp"

namespace little {

struct answer {
  int status = 200;
  std::string content;
};

inline std::string escaped(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += c;
  }
  return "\"" + out + "\"";
}
inline std::string product_name(unsigned id) {
  const std::string n = std::to_string(id);
  switch (id % 10) {
  case 0:
    return "Café table " + n;
  case 1:
    return "24\" monitor " + n;
  case 2:
    return "Salt & pepper <set> " + n;
  case 3:
    return "Tea \\ coffee tin " + n;
  case 4:
    return "Oil +5 °C 漆 " + n;
  default:
    return "Product " + n;
  }
}
inline unsigned long price(unsigned long id) { return 100 + id * 7919 % 99900; }
inline std::string number_after(std::string_view text, std::string_view name) {
  const std::size_t at = text.find(name);
  std::string out;
  for (std::size_t i = at + name.size(); at != text.npos && i < text.size(); ++i) {
    if (text[i] < '0' || text[i] > '9')
      break;
    out += text[i];
  }
  return out;
}
inline unsigned long value_after(std::string_view text, std::string_view name) {
  return std::strtoul(number_after(text, name).c_str(), nullptr, 10);
}
inline std::string two(unsigned value) { return (value < 10 ? "0" : "") + std::to_string(value); }
// So many seconds from now, by this computer's clock, in its quotes.
inline std::string time_in(long long seconds) {
  using namespace std::chrono;
  const auto when =
      floor<std::chrono::seconds>(system_clock::now()) + std::chrono::seconds(seconds);
  const auto midnight = floor<days>(when);
  const year_month_day date(midnight);
  const hh_mm_ss time(when - midnight);
  const auto of = [](auto part) { return two(static_cast<unsigned>(part.count())); };
  return "\"" + std::to_string(static_cast<int>(date.year())) + "-" +
         two(static_cast<unsigned>(date.month())) + "-" + two(static_cast<unsigned>(date.day())) +
         "T" + of(time.hours()) + ":" + of(time.minutes()) + ":" + of(time.seconds()) + "Z\"";
}
constexpr long long day_seconds = 86'400;

class shop {
public:
  // How many orders each customer has placed in this run already.
  unsigned new_orders = 2;

  // `who` is the customer whose token the request carries.
  answer ask(const load::request_text& what, unsigned who) const {
    const std::string_view path = what.path;
    if (what.method == "POST" && path == "/login")
      return {200, "{\"token\":\"" + std::string(41, 'x') +
                       "-_\",\"expires_at\":" + time_in(30 * day_seconds) + "}"};
    if (what.method == "POST" && path == "/logout")
      return {204, ""};
    if (what.method == "POST" && path == "/orders")
      return {201, placed(what.body)};
    if (path == "/me")
      return {200,
              "{\"id\":" + std::to_string(who) + ",\"name\":" +
                  escaped((who % 10 == 0 ? "Zoë O'Neil " : "Customer ") + std::to_string(who)) +
                  ",\"email\":\"customer" + std::to_string(who) + "@shop.test\"}"};
    if (path.starts_with("/products?"))
      return {200, page(value_after(path, "category="), value_after(path, "after="))};
    if (path.starts_with("/products/")) {
      const auto id = static_cast<unsigned>(value_after(path, "/products/"));
      std::string words;
      while (words.size() < 400)
        words += "Product " + std::to_string(id) + " is made of plain words, and it's \"sturdy\". ";
      words.resize(400);
      return {200, "{\"id\":" + std::to_string(id) + ",\"name\":" + escaped(product_name(id)) +
                       ",\"description\":" + escaped(words) + ",\"price_cents\":" +
                       std::to_string(price(id)) + ",\"stock\":" + stock(id) + "}"};
    }
    if (path == "/orders")
      return {200, list(who)};
    if (path.starts_with("/orders/")) {
      const auto id = static_cast<unsigned>(value_after(path, "/orders/"));
      if ((id - 1) % 10000 + 1 != who)
        return {404, "{\"error\":\"not_found\"}"};
      return {200, "{\"id\":" + std::to_string(id) + ",\"placed_at\":" + time_of(id) +
                       lines(first(id)) + "}"};
    }
    return {404, "{\"error\":\"not_found\"}"};
  }

private:
  using line = std::pair<unsigned long, unsigned long>; // product, quantity
  mutable unsigned placed_ = 0; // orders, each of which gets the next number

  static std::string stock(unsigned long id) { return id == 10000 ? "0" : "999999998"; }
  static std::string page(unsigned long category, unsigned long after) {
    std::string out;
    unsigned long last = 0;
    int count = 0;
    for (unsigned long id = after + 1; id <= 10000 && count < 20; ++id) {
      if (1 + (id - 1) % 20 != category)
        continue;
      out += std::string(out.empty() ? "" : ",") + "{\"id\":" + std::to_string(id) +
             ",\"name\":" + escaped(product_name(static_cast<unsigned>(id))) +
             ",\"price_cents\":" + std::to_string(price(id)) + ",\"stock\":" + stock(id) + "}";
      last = id;
      ++count;
    }
    return "{\"products\":[" + out + "],\"next\":" + (count == 20 ? std::to_string(last) : "null") +
           "}";
  }
  static std::vector<line> first(unsigned long order) {
    std::vector<line> out;
    for (unsigned long k = 0; k < 3; ++k)
      out.emplace_back(1 + (order * 3 + k * 37) % 9999, 1 + (order + k) % 3);
    return out;
  }
  static std::string total(const std::vector<line>& of) {
    unsigned long sum = 0;
    for (const auto& [product, quantity] : of)
      sum += quantity * price(product);
    return ",\"total_cents\":" + std::to_string(sum);
  }
  static std::string lines(std::vector<line> of) {
    std::sort(of.begin(), of.end());
    std::string out;
    for (const auto& [product, quantity] : of)
      out += std::string(out.empty() ? "" : ",") + "{\"product_id\":" + std::to_string(product) +
             ",\"name\":" + escaped(product_name(static_cast<unsigned>(product))) +
             ",\"quantity\":" + std::to_string(quantity) +
             ",\"price_cents\":" + std::to_string(price(product)) + "}";
    return total(of) + ",\"lines\":[" + out + "]";
  }
  // One in ten seconds, by whole days, hours and minutes, as a person would count.
  static std::string time_of(unsigned id) {
    unsigned day = 1, hour = 0, minute = 0;
    for (; id >= 24 * 360; id -= 24 * 360)
      ++day;
    for (; id >= 360; id -= 360)
      ++hour;
    for (; id >= 6; id -= 6)
      ++minute;
    return "\"2026-01-" + two(day) + "T" + two(hour) + ":" + two(minute) + ":" + two(id * 10) +
           "Z\"";
  }
  std::string list(unsigned who) const {
    std::string out;
    unsigned count = 0;
    const auto add = [&](unsigned id, const std::string& time, const std::string& sum) {
      if (++count <= 20)
        out += std::string(out.empty() ? "" : ",") + "{\"id\":" + std::to_string(id) +
               ",\"placed_at\":" + time + sum + "}";
    };
    for (unsigned i = new_orders; i != 0; --i)
      add(200'000 + i * 7, time_in(-60), ",\"total_cents\":4711");
    for (unsigned k = 20; k-- != 0;)
      add(who + 10000 * k, time_of(who + 10000 * k), total(first(who + 10000 * k)));
    return "{\"orders\":[" + out + "]}";
  }
  std::string placed(std::string_view body) const {
    std::vector<line> of;
    for (std::size_t at = body.find("product_id"); at != body.npos;
         at = body.find("product_id", at + 1))
      of.emplace_back(value_after(body.substr(at), "product_id\":"),
                      value_after(body.substr(at), "quantity\":"));
    return "{\"id\":" + std::to_string(200'000 + ++placed_) + ",\"placed_at\":" + time_in(0) +
           lines(std::move(of)) + "}";
  }
};

} // namespace little
