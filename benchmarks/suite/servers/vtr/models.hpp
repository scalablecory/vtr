// What the shop is asked, and what it answers. The order of the members is the contract's
// (benchmarks/suite/contract.md).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/json/members.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/web/json.hpp>

namespace shop {

using namespace vtr;

// A whole number from Least to Most in a path or a query. Any other text is answered with 400.
template <std::int64_t Least, std::int64_t Most>
struct whole {
  std::int64_t value = Least;

  static constexpr bool holds(std::int64_t number) noexcept {
    return Least <= number && number <= Most;
  }
  static std::optional<whole> from_text(std::string_view text) noexcept {
    const auto number = charconv::to_integer<std::int64_t>(text);
    if (!number || !holds(*number))
      return std::nullopt;
    return whole{*number};
  }
};
inline constexpr std::int64_t largest = (std::int64_t{1} << 53) - 1; // that JavaScript has exactly
using id = whole<1, largest>;
using behind_id = whole<0, largest>;
using category = whole<1, 0x7fffffff>;

// A moment as JSON has it, with a T between the day and the time and a Z behind them.
using moment = json::bounded<char, 20>;
inline moment at(const timebase::utc_time& when) {
  const auto text = timebase::format(when); // the day, a space, the time
  moment out;
  for (const char c : text.view().substr(0, 19))
    out.push_back(c == ' ' ? 'T' : c);
  out.push_back('Z');
  return out;
}

struct login_request {
  std::string_view email, password;
  static constexpr auto json = json::members();

  std::optional<web::problem> check() const {
    if (email.contains('\0')) // which no text in PostgreSQL has
      return web::problem{"an email has no such character", "/email"};
    return std::nullopt;
  }
};
struct login_answer {
  std::string_view token;
  moment expires_at;
  static constexpr auto json = json::members();
};

struct customer {
  std::int64_t id;
  std::string_view name, email;
  static constexpr auto json = json::members();
};

struct listed_product {
  std::int64_t id;
  std::string_view name;
  std::int32_t price_cents, stock;
  static constexpr auto json = json::members();
};
struct product_page {
  static constexpr std::size_t size = 20;
  std::span<const listed_product> products;
  std::optional<std::int64_t> next; // null when there are no more
  static constexpr auto json = json::members(json::null_when_empty(&product_page::next));
};
struct product {
  std::int64_t id;
  std::string_view name, description;
  std::int32_t price_cents, stock;
  static constexpr auto json = json::members();
};

struct wanted_line {
  std::int64_t product_id;
  std::int32_t quantity;
  static constexpr auto json = json::members();
};
struct order_request {
  std::span<const wanted_line> lines;
  static constexpr auto json = json::members(json::at_most(10, &order_request::lines));

  // Asked before the handler is called.
  std::optional<web::problem> check() const {
    if (lines.empty())
      return web::problem{"an order has a line", "/lines"};
    for (const wanted_line& line : lines)
      if (!id::holds(line.product_id) || line.quantity < 1 || line.quantity > 100 ||
          std::ranges::count(lines, line.product_id, &wanted_line::product_id) != 1)
        return web::problem{"each product once, from 1 to 100 of it", "/lines"};
    return std::nullopt;
  }
};

struct listed_order {
  std::int64_t id;
  moment placed_at;
  std::int64_t total_cents;
  static constexpr auto json = json::members();
};
struct order_list {
  std::span<const listed_order> orders;
  static constexpr auto json = json::members();
};

struct order_line {
  std::int64_t product_id;
  std::string_view name;
  std::int32_t quantity, price_cents;
  static constexpr auto json = json::members();
};
struct order {
  std::int64_t id;
  moment placed_at;
  std::int64_t total_cents;
  std::span<const order_line> lines;
  static constexpr auto json = json::members();
};

struct connection_counters {
  std::uint64_t open, behind, waited, waited_ns;
  static constexpr auto json = json::members();

  connection_counters& operator+=(const connection_counters& more) {
    open += more.open;
    behind += more.behind;
    waited += more.waited;
    waited_ns += more.waited_ns;
    return *this;
  }
};
// Of a core of a machine, since its clock began, in nanoseconds: busy, elapsed (exec::core_use).
using core_time = std::array<std::uint64_t, 2>;
// What a core of a machine did since its start; `connections` are those of TCP that are open
// now, with its own to the databases. Of its loop: how often it went round, and how often it slept.
struct core_work {
  std::uint64_t connections = 0, passes = 0, sleeps = 0, interrupts = 0;
  std::uint64_t frames_received = 0, frames_sent = 0;
  static constexpr auto json = json::members();
};
struct machine_work {
  std::uint64_t frames_between_cores = 0; // that came to one core and were for another
  std::span<const core_work> cores;       // by their numbers
  static constexpr auto json = json::members();
};
struct counters {
  connection_counters postgres, memcached;
  std::span<const core_time> busy_ns;       // of a machine without an operating system
  std::optional<machine_work> machine = {}; // the same
  static constexpr auto json = json::members();
};

} // namespace shop
