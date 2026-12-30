// The scenarios against a small shop that works out each answer from the request's text alone.
#include "../scenario.hpp"
#include "little_shop.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {

std::unique_ptr<load::scenario> named(std::string_view name, std::uint32_t count = 0,
                                      load::cold_line* cold = nullptr) {
  return load::make_scenario({std::string(name), count}, cold);
}
std::string replaced(std::string text, std::string_view old, std::string_view by) {
  const std::size_t at = text.find(old);
  REQUIRE(at != std::string::npos);
  return text.replace(at, old.size(), by);
}
// The time that stands behind the name `of`, in its quotes.
std::string time_behind(std::string_view text, std::string_view of) {
  const std::size_t at = text.find(of);
  REQUIRE(at != std::string_view::npos);
  return std::string(text.substr(at + of.size(), 22));
}
// The customer whose session it carries (data.sql).
unsigned customer(const load::call& one) { return 1 + (one.session - 1) % 10000; }

struct asked {
  load::call one;
  load::request_text text;
  little::answer answer;
};
asked next(load::scenario& from, load::draws& random, const little::shop& shop) {
  asked out{from.next(random, false), {}, {}};
  from.write(out.one, out.text);
  out.answer = shop.ask(out.text, customer(out.one));
  return out;
}

std::string rows(unsigned count) {
  std::string out;
  for (unsigned i = 1; i <= count; ++i)
    out += std::string(i == 1 ? "" : ",") + "{\"id\":" + std::to_string(i * 7) +
           ",\"randomNumber\":" + std::to_string(10001 - i) + "}";
  return out;
}

} // namespace

TEST_CASE("load: a mix asks for each call as often as its share says") {
  const auto browse = named("browse");
  load::draws random(1);
  constexpr int count = 200'000;
  std::map<std::string_view, int> seen;
  int cold = 0;
  for (int i = 0; i < count; ++i) {
    const load::call one = browse->next(random, false);
    ++seen[browse->calls()[one.number]];
    cold += one.cold;
  }
  // Their number varies by its root: 5 times that is under 1,200 of these.
  const std::map<std::string_view, int> shares = {
      {"GET /products", 40}, {"GET /products/{id}", 30}, {"GET /me", 10},
      {"GET /orders", 8},    {"GET /orders/{id}", 7},    {"POST /orders", 5}};
  CHECK_EQ(seen.size(), shares.size());
  for (const auto& [name, share] : shares) {
    CHECK(seen[name] > share * count / 100 - 1200);
    CHECK(seen[name] < share * count / 100 + 1200);
  }
  CHECK(cold > count / 20 - 600);
  CHECK(cold < count / 20 + 600);

  const auto with_login = named("browse-login");
  int logins = 0;
  for (int i = 0; i < count; ++i)
    logins += with_login->calls()[with_login->next(random, false).number] == "POST /login";
  CHECK(logins > 130);
  CHECK(logins < 270);
}

TEST_CASE("load: the right answer to each of the shop's calls is right, whatever was drawn") {
  std::set<std::string> texts;
  for (const load::scenario_line& each : load::scenarios()) {
    if (!each.shop)
      continue;
    const auto its = named(each.name);
    load::draws random(7);
    little::shop shop;
    for (unsigned i = 0; i < 3000; ++i) {
      shop.new_orders = i % 23; // more than a page, too
      const asked one = next(*its, random, shop);
      REQUIRE(one.answer.status != 404);
      CHECK_EQ(one.answer.status, its->right_status(one.one));
      if (!its->is_right(one.one, one.answer.content))
        CHECK_EQ(one.answer.content, one.text.path);
      CHECK(one.text.path.size() + one.text.token.size() + one.text.body.size() <
            load::scenario::most_text);
      CHECK_EQ(its->acts(one.one), one.text.method == "POST");
      CHECK_EQ(one.text.token.size(), one.text.path == "/login" ? 0U : 43U);
      texts.insert(one.text.path);
    }
  }
  CHECK(texts.contains("/products?category=20&after=0"));
  CHECK(texts.contains("/products?category=20&after=9600"));
  CHECK(texts.size() > 5000);
}

TEST_CASE("load: an answer of the shop with one byte wrong, less or more is wrong") {
  for (const std::string_view name :
       {"login", "me", "products", "product", "buy", "orders", "order"}) {
    const auto its = named(name);
    load::draws random(3);
    little::shop shop;
    for (unsigned new_orders : {0U, 2U, 20U}) {
      shop.new_orders = new_orders;
      const asked one = next(*its, random, shop);
      const std::string& right = one.answer.content;
      std::size_t taken = its->is_right(one.one, right + "}");
      for (std::size_t i = 0; i < right.size(); ++i) {
        std::string wrong = right;
        wrong[i] = '~';
        taken += its->is_right(one.one, wrong);
        taken += its->is_right(one.one, std::string_view(right).substr(0, i));
        if (right[i] >= '0' && right[i] <= '9' && (name == "me" || name == "order")) {
          wrong[i] = right[i] == '9' ? '1' : static_cast<char>(right[i] + 1);
          taken += its->is_right(one.one, wrong);
        }
      }
      CHECK_EQ(taken, 0U);
      CHECK(its->is_right(one.one, right)); // the last: an order's number is right once
    }
  }
}

TEST_CASE("load: what changes in the shop is held to what it can be") {
  load::draws random(5);
  const little::shop shop; // each customer has two new orders, 200014 and 200007
  const auto product = named("product");
  const asked one = next(*product, random, shop);
  REQUIRE(one.text.path != "/products/10000");
  const auto with_stock = [&](std::string_view stock) {
    return product->is_right(one.one, replaced(one.answer.content, "999999998", stock));
  };
  CHECK(with_stock("1"));
  CHECK(with_stock("1000000000"));
  CHECK(!with_stock("1000000001"));
  CHECK(!with_stock("0"));
  CHECK(!with_stock("01"));
  CHECK(!with_stock("99999999999999999999999"));

  asked sold_out = next(*product, random, shop); // one in 10,000, and this gives 20 chances
  for (int i = 0; i < 200'000 && sold_out.text.path != "/products/10000"; ++i)
    sold_out = next(*product, random, shop);
  REQUIRE(sold_out.text.path == "/products/10000");
  CHECK(product->is_right(sold_out.one, sold_out.answer.content));
  CHECK(!product->is_right(sold_out.one,
                           replaced(sold_out.answer.content, "\"stock\":0", "\"stock\":1")));

  const auto buy = named("buy");
  const asked bought = next(*buy, random, shop);
  CHECK(!buy->is_right(bought.one, replaced(bought.answer.content, "200001", "200000")));
  CHECK(!buy->is_right(bought.one, replaced(bought.answer.content, "200001", "9000000000")));
  CHECK(buy->is_right(bought.one, bought.answer.content));
  // A server that stores nothing can have the same number for each.
  const asked another = next(*buy, random, shop);
  CHECK(!buy->is_right(another.one, replaced(another.answer.content, "200002", "200001")));
  CHECK(buy->is_right(another.one, another.answer.content));

  const auto orders = named("orders");
  const asked list = next(*orders, random, shop);
  const std::string& right = list.answer.content;
  const std::string first = "{\"id\":" + std::to_string(190'000 + customer(list.one));
  CHECK(!orders->is_right(list.one, replaced(right, "4711", "0")));
  // Another customer's; and one of the start before a new one.
  CHECK(!orders->is_right(list.one, replaced(right, first, "{\"id\":189999")));
  const std::size_t at = right.find(first);
  const std::size_t behind = right.find("},", at) + 2;
  std::string mixed = right.substr(0, at) + right.substr(behind);
  mixed.insert(mixed.find('[') + 1, right.substr(at, behind - at));
  CHECK_EQ(mixed.size(), right.size());
  CHECK(!orders->is_right(list.one, mixed));
  // The same new one twice, and the older of them first.
  CHECK(!orders->is_right(list.one, replaced(right, "200007", "200014")));
  CHECK(!orders->is_right(list.one, replaced(right, "200007", "200021")));
  CHECK(orders->is_right(list.one, replaced(right, "200007", "200013")));
  // One row, 20 times.
  little::shop busy;
  busy.new_orders = 20;
  const asked full = next(*orders, random, busy);
  REQUIRE(orders->is_right(full.one, full.answer.content));
  const std::string row = full.answer.content.substr(11, full.answer.content.find("},") - 10);
  std::string same = "{\"orders\":[" + row;
  for (int i = 1; i < 20; ++i)
    same += "," + row;
  CHECK_EQ(same.size() + 2, full.answer.content.size());
  CHECK(!orders->is_right(full.one, same + "]}"));
  // The oldest is not there, and there is room for it.
  const std::size_t last = right.rfind(",{\"id\":");
  CHECK(!orders->is_right(list.one, right.substr(0, last) + "]}"));
  CHECK(!orders->is_right(list.one, "{\"orders\":[]}"));
  // Or it is there with another number.
  const std::size_t number = last + std::string_view(",{\"id\":").size();
  std::string other = right;
  other.replace(number, right.find(',', number) - number, "0");
  CHECK(!orders->is_right(list.one, other));
}

TEST_CASE("load: a time in an answer is one that is on a calendar, and that can be") {
  load::draws random(6);
  const little::shop shop;
  const auto login = named("login");
  const asked in = next(*login, random, shop);
  const std::string ends = time_behind(in.answer.content, "\"expires_at\":");
  const auto expires = [&](const std::string& when) {
    return login->is_right(in.one, replaced(in.answer.content, ends, when));
  };
  constexpr long long month = 30 * little::day_seconds;
  CHECK(expires(little::time_in(month + 3500)));
  CHECK(expires(little::time_in(month - 3500)));
  CHECK(!expires(little::time_in(month + 3700)));
  CHECK(!expires(little::time_in(month - 3700)));
  CHECK(!expires("\"9999-99-99T99:99:99Z\""));
  CHECK(!expires("\"0000-00-00T00:00:00Z\""));

  // An order of today, by each number that no calendar has, and by times that are too far off.
  const auto buy = named("buy");
  const asked bought = next(*buy, random, shop);
  const std::string now = time_behind(bought.answer.content, "\"placed_at\":");
  const auto placed = [&](const std::string& when) {
    return buy->is_right(bought.one, replaced(bought.answer.content, now, when));
  };
  const auto with = [&](std::size_t at, std::string_view part) {
    return std::string(now).replace(at, part.size(), part);
  };
  CHECK(!placed(with(6, "13")));
  CHECK(!placed(with(6, "00")));
  CHECK(!placed(with(9, "32")));
  CHECK(!placed(with(9, "00")));
  CHECK(!placed(with(12, "24")));
  CHECK(!placed(with(15, "60")));
  CHECK(!placed(with(18, "60")));
  CHECK(!placed(little::time_in(3700)));
  CHECK(!placed(little::time_in(-3700)));
  CHECK(placed(little::time_in(-3500)));

  // One in a list may be from any time since the shop's data end, and not from the future.
  const auto orders = named("orders");
  const asked list = next(*orders, random, shop);
  const std::string newest = time_behind(list.answer.content, "\"placed_at\":");
  const auto listed = [&](const std::string& when) {
    return orders->is_right(list.one, replaced(list.answer.content, newest, when));
  };
  CHECK(listed("\"2026-02-28T23:59:59Z\""));
  CHECK(!listed("\"2026-02-29T23:59:59Z\"")); // no leap year
  CHECK(!listed("\"2025-12-31T23:59:59Z\""));
  CHECK(!listed(little::time_in(3700)));
}

TEST_CASE("load: the calls that change the shop's tables say by how many rows") {
  const auto all = named("browse-login");
  std::map<std::string_view, std::pair<int, int>> leaves; // orders, sessions
  for (std::size_t i = 0; i < all->calls().size(); ++i)
    leaves[all->calls()[i]] = {all->leaves(i).orders, all->leaves(i).sessions};
  CHECK((leaves["POST /orders"] == std::pair(1, 0)));
  CHECK((leaves["POST /login"] == std::pair(0, 1)));
  CHECK((leaves["GET /orders"] == std::pair(0, 0)));
  CHECK_EQ(named("logout")->leaves(0).sessions, -1);
  // And which are asked with a session: all but the one that makes it.
  for (std::size_t i = 0; i < all->calls().size(); ++i)
    CHECK_EQ(all->has_session(i), all->calls()[i] != "POST /login");
  CHECK_EQ(all->customer_of({.session = 10'000}), 10'000u);
  CHECK_EQ(all->customer_of({.session = 10'001, .cold = true}), 1u);
}

TEST_CASE("load: two runs on one database take different cold sessions") {
  load::cold_line line;
  const auto one = named("logout", 0, &line);
  const auto two = named("me", 0, &line);
  load::draws random(8);
  std::set<std::uint32_t> seen;
  int cold = 0;
  for (int i = 0; i < 2000; ++i) {
    for (load::scenario* const each : {one.get(), two.get()}) {
      const load::call its = each->next(random, false);
      cold += its.cold;
      if (its.cold)
        CHECK(seen.insert(its.session).second);
    }
  }
  CHECK(cold > 2050);
  CHECK_EQ(line.next, 1U + static_cast<unsigned>(cold)); // where the next one begins
  CHECK_EQ(two->cold()->next, line.next);
}

TEST_CASE("load: a cold session goes along once, and the scenario tells when there are too few") {
  load::cold_line line{.next = 199'901, .last = 200'000};
  const auto me = named("me", 0, &line);
  load::draws random(9);
  std::set<std::uint32_t> seen;
  int cold = 0;
  while (!me->cold()->too_few) {
    const load::call one = me->next(random, false);
    if (!one.cold)
      continue;
    ++cold;
    CHECK(seen.insert(one.session).second);
    if (cold == 100) {
      CHECK_EQ(me->cold()->next, 200'001U);
      CHECK(!me->cold()->too_few); // all are used, and none was missing
    }
  }
  CHECK_EQ(cold, 100);
  CHECK_EQ(*seen.begin(), 199'901U);
  CHECK_EQ(*seen.rbegin(), 200'000U);
  CHECK_EQ(me->cold()->next, 200'001U);
  for (int i = 0; i < 1000; ++i) {
    const load::call one = me->next(random, false);
    CHECK(!one.cold);
    CHECK(one.session >= 1 && one.session <= 10'000);
  }
}

TEST_CASE("load: the requests of the warm-up bring every session along, and no cold one") {
  const auto browse = named("browse");
  load::draws random(2);
  std::set<std::uint32_t> seen;
  for (int i = 0; i < 10'000; ++i) {
    const load::call one = browse->next(random, true);
    CHECK(!one.cold);
    seen.insert(one.session);
  }
  CHECK_EQ(seen.size(), 10'000U);
  CHECK_EQ(browse->cold()->next, 1U);
  // Who signs out needs a session of its own each time, whenever.
  const auto logout = named("logout");
  CHECK_EQ(logout->next(random, true).session, 1U);
  CHECK_EQ(logout->next(random, true).session, 2U);
  CHECK_EQ(logout->next(random, false).session, 3U);
}

TEST_CASE("load: a session's token is the one that the database has") {
  const auto me = named("me");
  const auto token_of = [&](std::uint32_t session, bool cold) {
    load::request_text text;
    me->write({.drawn = 0, .session = session, .number = 0, .cold = cold}, text);
    return text.token;
  };
  // From Python's hashlib and base64.
  CHECK_EQ(token_of(1, false), "UJ9ZwY7sp34XmmUuIo_sYLWRt1T5xdg13OnRQM1dTmE");
  CHECK_EQ(token_of(10'000, false), "XVBq1_KX4V6YjHPHl41PJusJif_C2AQVjd-cddEKnwE");
  CHECK_EQ(token_of(1, true), "TCIwdZmpS7FUXtfhiHUWKhWZlu5Le6txog2Bn4qJM0k");
  CHECK_EQ(token_of(200'000, true), "c4r7EFjdxiDQUhg7XDvClz7ERRMqUvRdUQJnIVXODjI");
}

TEST_CASE("load: a first look has one of each call that the scenario makes") {
  load::draws random(4);
  for (const load::scenario_line& each : load::scenarios()) {
    const auto its = named(each.name);
    REQUIRE(its != nullptr);
    CHECK_EQ(its->cold().has_value(), each.shop);
    for (std::size_t i = 0; i < its->calls().size(); ++i) {
      const load::call one = its->one_of(i, random);
      CHECK_EQ(one.number, i);
      load::request_text text;
      its->write(one, text);
      const std::string_view name = its->calls()[i];
      CHECK(name.starts_with(text.method));
      CHECK_EQ(name.substr(text.method.size() + 1, 4), std::string_view(text.path).substr(0, 4));
    }
  }
  CHECK_EQ(named("browse")->calls().size(), 6U);
  CHECK_EQ(named("browse-login")->calls().size(), 7U);
  CHECK(named("brows") == nullptr);
}

TEST_CASE("load: what the databases computed is told for each scenario that asks them") {
  const std::set<std::string_view> asks_nothing = {"plaintext", "json", "cached-queries"};
  for (const load::scenario_line& each : load::scenarios())
    CHECK_EQ(each.uses_database, !asks_nothing.contains(each.name));
}

TEST_CASE("load: TechEmpower's tests take as many rows as were asked for, and numbers in range") {
  const auto check = [](std::string_view name, std::uint32_t count, std::string_view content) {
    const auto its = named(name, count);
    return its->is_right({}, content);
  };
  const auto path = [](std::string_view name, std::uint32_t count) {
    load::request_text text;
    named(name, count)->write({}, text);
    return text.path;
  };
  CHECK_EQ(path("queries", 0), "/queries?queries=20");
  CHECK_EQ(path("updates", 5), "/updates?queries=5");
  CHECK_EQ(path("cached-queries", 0), "/cached-queries?count=100");
  CHECK(check("plaintext", 0, "Hello, World!"));
  CHECK(!check("plaintext", 0, "Hello, World"));
  CHECK(check("json", 0, "{\"message\":\"Hello, World!\"}"));
  CHECK(!check("json", 0, "{\"message\": \"Hello, World!\"}"));
  CHECK(check("db", 0, rows(1)));
  CHECK(!check("db", 0, "[" + rows(1) + "]"));
  for (const std::string_view name : {"queries", "updates", "cached-queries"}) {
    CHECK(check(name, 5, "[" + rows(5) + "]"));
    CHECK(!check(name, 5, "[" + rows(4) + "]"));
    CHECK(!check(name, 5, "[" + rows(6) + "]"));
    CHECK(!check(name, 1, rows(1)));
    CHECK(check(name, 500, "[" + rows(500) + "]"));
  }
  const std::string twice = "[" + rows(1) + "," + rows(1) + "]";
  CHECK(check("queries", 2, twice)); // each is drawn for itself
  CHECK(!check("updates", 2, twice));
  const auto one_row = [](std::string_view id, std::string_view number) {
    return "{\"id\":" + std::string(id) + ",\"randomNumber\":" + std::string(number) + "}";
  };
  CHECK(check("db", 0, one_row("10000", "10000")));
  CHECK(!check("db", 0, one_row("10001", "1")));
  CHECK(!check("db", 0, one_row("1", "10001")));
  CHECK(!check("db", 0, one_row("0", "1")));
  CHECK(!check("db", 0, one_row("1", "0")));
}

TEST_CASE("load: the page of the fortunes has all thirteen in their order") {
  const auto fortunes = named("fortunes");
  const auto page = [](std::vector<unsigned> order) {
    std::string out = "<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table><tr>"
                      "<th>id</th><th>message</th></tr>";
    for (const unsigned each : order)
      out += "<tr><td>" + std::to_string(each) + "</td><td>words &amp; more</td></tr>";
    return out + "</table></body></html>";
  };
  CHECK(fortunes->is_right({}, page({11, 4, 5, 2, 8, 0, 3, 7, 10, 6, 9, 1, 12})));
  CHECK(!fortunes->is_right({}, page({11, 4, 5, 2, 8, 3, 0, 7, 10, 6, 9, 1, 12})));
  CHECK(!fortunes->is_right({}, page({11, 4, 5, 2, 8, 3, 7, 10, 6, 9, 1, 12})));
  std::string raw = page({11, 4, 5, 2, 8, 0, 3, 7, 10, 6, 9, 1, 12});
  raw.replace(raw.find("words"), 5, "<script>"); // not escaped
  CHECK(!fortunes->is_right({}, raw));
}
