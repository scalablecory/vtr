// The shop of contract.md: its two mixes, and each of its calls alone. The data at the start come
// from formulas (data.sql), and the same formulas say here what each answer has to be. Of what
// changes in a run (the stock, new orders) the form is checked.
#include "scenario.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/sha2.hpp>

namespace load {
namespace {

constexpr std::uint32_t customers = 10'000;
constexpr std::uint32_t products = 10'000;
constexpr std::uint32_t categories = 20;
constexpr std::uint32_t on_a_page = 20;
constexpr std::uint32_t first_orders = 50'000; // those at the start, five for each customer
constexpr std::size_t token_size = 43;

// The names of the calls, in the contract's order.
constexpr std::array<std::string_view, 8> names = {
    "POST /login",        "POST /logout", "GET /me",     "GET /products",
    "GET /products/{id}", "POST /orders", "GET /orders", "GET /orders/{id}"};
enum kind : std::uint8_t { login, logout, me, page, product, buy, orders, order };

// The base64url of the SHA-256 of these words.
void add_token(std::string& out, std::string_view words) {
  constexpr std::string_view letters =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  const vtr::crypto::sha256::digest digest = vtr::crypto::sha256::hash(words);
  std::uint32_t bits = 0;
  int held = 0;
  for (const std::byte each : digest) {
    bits = bits << 8 | std::to_integer<std::uint32_t>(each);
    for (held += 8; held >= 6; held -= 6)
      out += letters[bits >> (held - 6) & 63];
  }
  out += letters[bits << (6 - held) & 63];
}

std::uint32_t price_of(std::uint32_t id) noexcept {
  return 100 + static_cast<std::uint32_t>(std::uint64_t{id} * 7919 % 99'900);
}
// As JSON has it, in its quotes.
void product_name(content_check& in, std::uint32_t id) {
  constexpr std::array<std::string_view, 5> special = {"\"Café table ", "\"24\\\" monitor ",
                                                       "\"Salt & pepper <set> ",
                                                       "\"Tea \\\\ coffee tin ", "\"Oil +5 °C 漆 "};
  in.is(id % 10 < special.size() ? special[id % 10] : "\"Product ").is(id).is("\"");
}
// The first 400 characters of a sentence that is said again and again.
void description(content_check& in, std::uint32_t id) {
  std::array<char, 80> text;
  const int size = std::snprintf(text.data(), text.size(),
                                 "Product %u is made of plain words, and it's \"sturdy\". ", id);
  const std::string_view one(text.data(), static_cast<std::size_t>(size));
  in.is("\"");
  for (std::size_t left = 400; left != 0;) {
    std::string_view part = one.substr(0, left);
    left -= part.size();
    for (std::size_t quote = part.find('"'); quote != std::string_view::npos;
         quote = part.find('"')) {
      in.is(part.substr(0, quote)).is("\\\"");
      part.remove_prefix(quote + 1);
    }
    in.is(part);
  }
  in.is("\"");
}

struct line {
  std::uint32_t product, quantity;
};
using three_lines = std::array<line, 3>;
three_lines sorted(three_lines lines) noexcept {
  std::ranges::sort(lines, {}, &line::product);
  return lines;
}
std::uint64_t total_of(const three_lines& lines) noexcept {
  std::uint64_t out = 0;
  for (const line& each : lines)
    out += std::uint64_t{each.quantity} * price_of(each.product);
  return out;
}

// The order `id` of those at the start.
three_lines first_lines(std::uint32_t id) noexcept {
  three_lines out;
  for (std::uint32_t k = 0; k < 3; ++k)
    out[k] = {1 + (id * 3 + k * 37) % 9999, 1 + (id + k) % 3};
  return sorted(out);
}
// In its quotes: so many minutes after 2026 began, which are fewer than 60 days.
std::string first_time(std::uint32_t id) {
  const std::uint32_t day = id / 1440;
  std::array<char, 40> text;
  std::snprintf(text.data(), text.size(), "\"2026-%02u-%02uT%02u:%02u:00Z\"", day < 31 ? 1U : 2U,
                day < 31 ? day + 1 : day - 30, id / 60 % 24, id % 60);
  return text.data();
}

// "[{...},{...}]" of an order.
void order_lines(content_check& in, const three_lines& lines) {
  std::string_view before = "[{\"product_id\":";
  for (const line& each : lines) {
    in.is(before).is(each.product).is(",\"name\":");
    product_name(in, each.product);
    in.is(",\"quantity\":").is(each.quantity).is(",\"price_cents\":").is(price_of(each.product));
    before = "},{\"product_id\":";
  }
  in.is("}]");
}

class shop final : public scenario {
public:
  // Of 1,000 requests so many are each call.
  using shares = std::array<std::uint16_t, names.size()>;

  shop(const shares& of, std::uint32_t cold_from) : cold_(cold_from) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < of.size(); ++i) {
      sum += of[i];
      up_to_[i] = sum;
      if (of[i] != 0) {
        place_[i] = static_cast<std::uint8_t>(names_.size());
        kinds_.push_back(static_cast<kind>(i));
        names_.push_back(names[i]);
      }
    }
    VTR_ASSERT(sum == 1000);
    tokens_.reserve(customers);
    for (std::uint32_t i = 1; i <= customers; ++i)
      add_token(tokens_.emplace_back(), "bench-session-" + std::to_string(i));
  }

  [[nodiscard]] std::span<const std::string_view> calls() const noexcept override { return names_; }

  [[nodiscard]] call next(draws& random, bool warms) noexcept override {
    const std::uint32_t at = random.below(1000);
    std::size_t which = 0;
    while (at >= up_to_[which])
      ++which;
    return with_session(static_cast<kind>(which), random, warms);
  }
  [[nodiscard]] call one_of(std::size_t number, draws& random) noexcept override {
    return with_session(kinds_[number], random, true);
  }

  void write(const call& one, request_text& out) const override {
    out.method = acts(one) ? "POST" : "GET";
    out.path.clear();
    out.token.clear();
    out.body.clear();
    const std::uint32_t who = customer(one);
    draws detail(one.drawn);
    switch (kinds_[one.number]) {
    case login:
      out.path = "/login";
      out.body = "{\"email\":\"customer" + std::to_string(who) +
                 "@shop.test\",\"password\":\"password-" + std::to_string(who % 10) + "\"}";
      return;
    case logout:
      out.path = "/logout";
      break;
    case me:
      out.path = "/me";
      break;
    case page: {
      const page_of its(detail);
      out.path = "/products?category=" + std::to_string(its.category) +
                 "&after=" + std::to_string(its.after());
      break;
    }
    case product:
      out.path = "/products/" + std::to_string(1 + detail.below(products));
      break;
    case buy: {
      out.path = "/orders";
      char before = '[';
      out.body = "{\"lines\":";
      for (const line& each : wanted(detail)) {
        out.body += before;
        out.body += "{\"product_id\":" + std::to_string(each.product) +
                    ",\"quantity\":" + std::to_string(each.quantity) + "}";
        before = ',';
      }
      out.body += "]}";
      break;
    }
    case orders:
      out.path = "/orders";
      break;
    case order:
      out.path = "/orders/" + std::to_string(who + customers * detail.below(5));
      break;
    }
    if (one.cold)
      add_token(out.token, "bench-cold-" + std::to_string(one.session));
    else
      out.token = tokens_[one.session - 1];
  }

  [[nodiscard]] std::uint16_t right_status(const call& one) const noexcept override {
    switch (kinds_[one.number]) {
    case logout:
      return 204;
    case buy:
      return 201;
    default:
      return 200;
    }
  }

  [[nodiscard]] bool is_right(const call& one, std::string_view content) const override {
    content_check in(content);
    const std::uint32_t who = customer(one);
    draws detail(one.drawn);
    switch (kinds_[one.number]) {
    case login: {
      in.is("{\"token\":\"");
      (void)in.bytes(token_size, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_';
      });
      in.is("\",\"expires_at\":");
      in.time();
      in.is("}");
      break;
    }
    case logout:
      break;
    case me:
      in.is("{\"id\":").is(who).is(",\"name\":\"").is(who % 10 == 0 ? "Zoë O'Neil " : "Customer ");
      in.is(who).is("\",\"email\":\"customer").is(who).is("@shop.test\"}");
      break;
    case page: {
      const page_of its(detail);
      std::string_view before = "{\"products\":[{\"id\":";
      std::uint32_t id = its.after() == 0 ? its.category : its.after() + categories;
      for (std::uint32_t i = 0; i < on_a_page; ++i, id += categories) {
        in.is(before).is(id).is(",\"name\":");
        product_name(in, id);
        in.is(",\"price_cents\":").is(price_of(id)).is(",\"stock\":");
        stock(in, id);
        before = "},{\"id\":";
      }
      in.is("}],\"next\":").is(id - categories).is("}");
      break;
    }
    case product: {
      const std::uint32_t id = 1 + detail.below(products);
      in.is("{\"id\":").is(id).is(",\"name\":");
      product_name(in, id);
      in.is(",\"description\":");
      description(in, id);
      in.is(",\"price_cents\":").is(price_of(id)).is(",\"stock\":");
      stock(in, id);
      in.is("}");
      break;
    }
    case buy: {
      const three_lines lines = sorted(wanted(detail));
      in.is("{\"id\":");
      in.need(in.number() > first_orders);
      in.is(",\"placed_at\":");
      in.time();
      in.is(",\"total_cents\":").is(total_of(lines)).is(",\"lines\":");
      order_lines(in, lines);
      in.is("}");
      break;
    }
    case orders:
      own_orders(in, who);
      break;
    case order: {
      const std::uint32_t id = who + customers * detail.below(5);
      const three_lines lines = first_lines(id);
      in.is("{\"id\":").is(id).is(",\"placed_at\":").is(first_time(id));
      in.is(",\"total_cents\":").is(total_of(lines)).is(",\"lines\":");
      order_lines(in, lines);
      in.is("}");
      break;
    }
    }
    return in.whole();
  }

  [[nodiscard]] bool acts(const call& one) const noexcept override {
    const kind its = kinds_[one.number];
    return its == login || its == logout || its == buy;
  }

  [[nodiscard]] std::optional<cold_use> cold() const noexcept override {
    const std::uint32_t next = cold_.load(std::memory_order_relaxed);
    return cold_use{std::min(next, cold_sessions + 1), next > cold_sessions + 1};
  }

private:
  struct page_of {
    std::uint32_t category, number;
    explicit page_of(draws& detail) noexcept
        : category(1 + detail.below(categories)),
          number(detail.below(products / categories / on_a_page)) {}
    // The last product of the page before; 0 for the first page.
    [[nodiscard]] std::uint32_t after() const noexcept {
      return number == 0 ? 0 : category + categories * (number * on_a_page - 1);
    }
  };

  // One to three of each of three products, of which there is enough: product 10,000 has none.
  static three_lines wanted(draws& detail) noexcept {
    const std::uint32_t first = detail.below(9999);
    const std::uint32_t step = 1 + detail.below(3332);
    three_lines out;
    for (std::uint32_t k = 0; k < 3; ++k)
      out[k] = {1 + (first + k * step) % 9999, 1 + detail.below(3)};
    return out;
  }
  static void stock(content_check& in, std::uint32_t id) noexcept {
    const std::uint64_t left = in.number();
    in.need(id == products ? left == 0 : left > 0 && left <= 1'000'000'000);
  }
  static std::uint32_t customer(const call& one) noexcept {
    return 1 + (one.session - 1) % customers;
  }

  // The newest 20: those of this run, and behind them the five of the start, as far as they fit.
  static void own_orders(content_check& in, std::uint32_t who) {
    std::uint32_t known = who + 4 * customers; // the next one of the start; 0: all were there
    std::uint32_t count = 0;
    std::string_view before = "{\"orders\":[{\"id\":";
    while (count < on_a_page && in.next_is(before)) {
      const std::uint64_t id = in.is(before).number();
      in.is(",\"placed_at\":");
      if (id > first_orders) {
        in.need(known == who + 4 * customers); // it is newer than all of those
        in.time();
        in.is(",\"total_cents\":");
        in.need(in.number() != 0);
      } else {
        in.need(id == known && known != 0);
        if (!in.good())
          return;
        in.is(first_time(known)).is(",\"total_cents\":").is(total_of(first_lines(known)));
        known = known > customers ? known - customers : 0;
      }
      ++count;
      before = "},{\"id\":";
    }
    in.need(count == on_a_page || known == 0);
    in.is("}]}");
  }

  call with_session(kind which, draws& random, bool warms) noexcept {
    call out{.drawn = random.next(), .session = 1, .number = place_[which], .cold = false};
    // Who signs out cannot do it twice.
    out.cold = which == logout || (which != login && !warms && random.below(100) < cold_in_100);
    if (out.cold) {
      out.session = cold_.load(std::memory_order_relaxed);
      while (out.session <= cold_sessions + 1 &&
             !cold_.compare_exchange_weak(out.session, out.session + 1, std::memory_order_relaxed))
        ;
      if (out.session <= cold_sessions)
        return out;
      out.cold = false; // cold() tells of it
    }
    out.session = 1 + (warms ? in_turn_.fetch_add(1, std::memory_order_relaxed) % customers
                             : random.below(customers));
    return out;
  }

  std::array<std::uint32_t, names.size()> up_to_{};
  std::array<std::uint8_t, names.size()> place_{}; // in the two below
  std::vector<kind> kinds_;
  std::vector<std::string_view> names_;
  std::vector<std::string> tokens_; // of the sessions that are used again and again
  std::atomic<std::uint32_t> cold_;
  std::atomic<std::uint32_t> in_turn_{0};
};

} // namespace

std::unique_ptr<scenario> make_shop(std::string_view name, std::uint32_t cold_from) {
  struct entry {
    std::string_view name;
    shop::shares of;
  };
  //                             login out  me  page product buy orders order
  constexpr std::array<entry, 10> all = {{
      {"browse", {0, 0, 100, 400, 300, 50, 80, 70}},
      // The login takes the place of one product in 1,000 requests.
      {"browse-login", {1, 0, 100, 400, 299, 50, 80, 70}},
      {"login", {1000, 0, 0, 0, 0, 0, 0, 0}},
      {"logout", {0, 1000, 0, 0, 0, 0, 0, 0}},
      {"me", {0, 0, 1000, 0, 0, 0, 0, 0}},
      {"products", {0, 0, 0, 1000, 0, 0, 0, 0}},
      {"product", {0, 0, 0, 0, 1000, 0, 0, 0}},
      {"buy", {0, 0, 0, 0, 0, 1000, 0, 0}},
      {"orders", {0, 0, 0, 0, 0, 0, 1000, 0}},
      {"order", {0, 0, 0, 0, 0, 0, 0, 1000}},
  }};
  for (const entry& each : all)
    if (each.name == name)
      return std::make_unique<shop>(each.of, cold_from);
  return nullptr;
}

} // namespace load
