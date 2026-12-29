// The shop with a made-up PostgreSQL, a made-up memcached and a made-up network: what a customer
// sees, and what each of the servers is asked. conformance.py has the whole contract, with real
// servers.
#include "../shop.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/memcached/testing/cache_server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/postgres/testing/database_server.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/predictable.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using postgres::testing::reply;
using postgres::testing::whole_number;

namespace {

using network = net::testing::made_up_network;

constexpr std::uint32_t int8 = 20, int4 = 23, text = 25, moment = 1184;

// Microseconds since 2000, as PostgreSQL counts them.
std::string time_value(std::int64_t unix_s) { return whole_number((unix_s - 946684800) * 1000000); }

// The numbers in a value that is a list of them.
std::vector<std::int64_t> list(const std::string& value) {
  std::vector<std::int64_t> out;
  for (std::size_t at = 20; at < value.size();) {
    const auto size = static_cast<std::size_t>(value[at + 3]);
    std::int64_t number = 0;
    for (std::size_t i = 0; i < size; ++i)
      number = number << 8 | static_cast<unsigned char>(value[at + 4 + i]);
    out.push_back(number);
    at += 4 + size;
  }
  return out;
}

// What the database has: two customers, some lamps, and what the shop puts there.
struct data {
  struct lamp {
    std::string name;
    std::int64_t price, stock;
  };
  struct order {
    std::int64_t customer, total;
    std::vector<std::int64_t> products, quantities, prices;
  };
  static constexpr std::int64_t ordered_at = 1782907200; // 2026-07-01T12:00:00Z

  std::map<std::int64_t, lamp> lamps;
  std::map<std::string, std::pair<std::int64_t, std::int64_t>> sessions; // customer, end
  std::map<std::int64_t, order> orders;
  std::vector<std::pair<std::int64_t, std::int64_t>> taken; // by the transaction that is open
  postgres::testing::made_up_database knows;

  static std::string name_of(std::int64_t customer) { return customer == 1 ? "Mia" : "Zoë"; }
  static std::string email_of(std::int64_t customer) {
    return customer == 1 ? "mia@shop.test" : "zoe@shop.test";
  }

  data() {
    for (int id = 1; id <= 21; ++id)
      lamps[id] = {"lamp " + std::to_string(id), 100 * id, 5};
    random::seeded_source same(3);
    random::predictable_on_purpose chance(same);
    const std::string line(
        crypto::keep_password("bulb", crypto::argon2_cost::small_machine(), chance).view());

    knows.password = "shop";
    knows.on("select id, name, password_line from customers where email = $1",
             {{"id", int8}, {"name", text}, {"password_line", text}}, [line](const auto& given) {
               for (const std::int64_t id : {1, 2})
                 if (given.text(0) == email_of(id))
                   return reply::of({{whole_number(id), name_of(id), line}});
               return reply{};
             });
    knows.on("insert into sessions (token_hash, customer_id, expires_at) values ($1, $2, $3)", {},
             [this](const auto& given) {
               sessions[given.text(0)] = {given.whole(1), given.whole(2) / 1000000 + 946684800};
               return reply::done("INSERT 0 1");
             });
    knows.on("delete from sessions where token_hash = $1", {}, [this](const auto& given) {
      sessions.erase(given.text(0));
      return reply::done("DELETE 1");
    });
    knows.on("select c.id, c.email, c.name, s.expires_at "
             "from sessions s join customers c on c.id = s.customer_id "
             "where s.token_hash = $1 and s.expires_at > now()",
             {{"id", int8}, {"email", text}, {"name", text}, {"expires_at", moment}},
             [this](const auto& given) {
               const auto it = sessions.find(given.text(0));
               if (it == sessions.end())
                 return reply{};
               const auto [id, end] = it->second;
               return reply::of({{whole_number(id), email_of(id), name_of(id), time_value(end)}});
             });
    knows.on("select id, name, price_cents, stock from products "
             "where category = $1 and id > $2 order by id limit 20",
             {{"id", int8}, {"name", text}, {"price_cents", int4}, {"stock", int4}},
             [this](const auto& given) {
               reply out;
               for (const auto& [id, it] : lamps)
                 if (given.whole(0) == 1 && id > given.whole(1) && out.rows.size() < 20)
                   out.rows.push_back({whole_number(id), it.name, whole_number(it.price, 4),
                                       whole_number(it.stock, 4)});
               return out;
             });
    knows.on("select id, name, description, price_cents, stock from products where id = $1",
             {{"id", int8},
              {"name", text},
              {"description", text},
              {"price_cents", int4},
              {"stock", int4}},
             [this](const auto& given) {
               const auto it = lamps.find(given.whole(0));
               if (it == lamps.end())
                 return reply{};
               return reply::of(
                   {{whole_number(it->first), it->second.name, "It \"shines\".\n",
                     whole_number(it->second.price, 4), whole_number(it->second.stock, 4)}});
             });
    knows_of_orders();
  }

  void knows_of_orders() {
    const auto undo = [this](const auto&) {
      for (const auto& [id, pieces] : std::exchange(taken, {}))
        lamps[id].stock += pieces;
      return reply::done("ROLLBACK");
    };
    knows.on("rollback", {}, undo);
    knows.on("commit", {}, [this](const auto&) {
      taken.clear();
      return reply::done("COMMIT");
    });
    knows.on("select id from products where id = any($1::bigint[]) order by id for update",
             {{"id", int8}}, [](const auto&) { return reply{}; });
    knows.on("update products p set stock = p.stock - w.quantity "
             "from unnest($1::bigint[], $2::int[]) as w(product_id, quantity) "
             "where p.id = w.product_id and p.stock >= w.quantity "
             "returning p.id, p.name, p.price_cents",
             {{"id", int8}, {"name", text}, {"price_cents", int4}}, [this](const auto& given) {
               const auto ids = list(given.text(0)), pieces = list(given.text(1));
               reply out;
               for (std::size_t i = ids.size(); i-- > 0;) { // in an order of its own
                 const auto it = lamps.find(ids[i]);
                 if (it == lamps.end() || it->second.stock < pieces[i])
                   continue;
                 it->second.stock -= pieces[i];
                 taken.emplace_back(ids[i], pieces[i]);
                 out.rows.push_back(
                     {whole_number(ids[i]), it->second.name, whole_number(it->second.price, 4)});
               }
               return out;
             });
    knows.on("with placed as ( "
             "insert into orders (customer_id, total_cents) values ($1, $2) "
             "returning id, placed_at "
             "), kept as ( "
             "insert into order_lines (order_id, product_id, quantity, price_cents) "
             "select placed.id, l.* "
             "from placed, unnest($3::bigint[], $4::int[], $5::int[]) as l "
             ") select id, placed_at from placed",
             {{"id", int8}, {"placed_at", moment}}, [this](const auto& given) {
               const auto id = static_cast<std::int64_t>(orders.size()) + 1;
               orders[id] = {given.whole(0), given.whole(1), list(given.text(2)),
                             list(given.text(3)), list(given.text(4))};
               return reply::of({{whole_number(id), time_value(ordered_at)}});
             });
    knows.on("select id, placed_at, total_cents from orders "
             "where customer_id = $1 order by id desc limit 20",
             {{"id", int8}, {"placed_at", moment}, {"total_cents", int8}},
             [this](const auto& given) {
               reply out;
               for (const auto& [id, it] : orders)
                 if (it.customer == given.whole(0))
                   out.rows.insert(out.rows.begin(), {whole_number(id), time_value(ordered_at),
                                                      whole_number(it.total)});
               return out;
             });
    knows.on("select o.id, o.placed_at, o.total_cents, l.product_id, p.name, l.quantity, "
             "l.price_cents from orders o join order_lines l on l.order_id = o.id join products p "
             "on p.id = l.product_id where o.id = $1 and o.customer_id = $2 order by l.product_id",
             {{"id", int8},
              {"placed_at", moment},
              {"total_cents", int8},
              {"product_id", int8},
              {"name", text},
              {"quantity", int4},
              {"price_cents", int4}},
             [this](const auto& given) {
               reply out;
               const auto it = orders.find(given.whole(0));
               if (it == orders.end() || it->second.customer != given.whole(1))
                 return out;
               for (std::size_t i = 0; i < it->second.products.size(); ++i)
                 out.rows.push_back(
                     {whole_number(it->first), time_value(ordered_at),
                      whole_number(it->second.total), whole_number(it->second.products[i]),
                      lamps[it->second.products[i]].name, whole_number(it->second.quantities[i], 4),
                      whole_number(it->second.prices[i], 4)});
               std::ranges::sort(out.rows, {}, [](const reply::row& row) { return *row[3]; });
               return out;
             });
  }
};

// Everything that takes part, and a customer's calls.
struct scene {
  scene(network& on, data& has) : net(on), database(on, has.knows), cache(on), web(on), kept(has) {}

  network& net;
  postgres::testing::database_server<network> database;
  memcached::testing::cache_server<network> cache;
  web::client<network, network::resolver_type> web;
  data& kept;
  std::string scheme = "Bearer", token;

  // The status and the body: "200 {...}".
  task<std::string> ask(std::string method, std::string path, std::string body = {}) {
    const std::string bearer = scheme + " " + token;
    const http::field with[] = {{"Authorization", bearer}, {"Content-Type", "application/json"}};
    const std::string address = "http://127.0.0.1:8080" + path;
    auto got = co_await web.request(method, address, std::string_view(body),
                                    {.extra = std::span<const http::field>(with)});
    co_return std::to_string(got.status()) + " " + std::string(co_await got.text());
  }
  task<std::string> get(std::string path) { return ask("GET", std::move(path)); }
  task<std::string> sign_in(std::string email = "mia@shop.test", std::string password = "bulb") {
    std::string got = co_await ask(
        "POST", "/login", R"({"email":")" + email + R"(","password":")" + password + R"("})");
    if (got.starts_with("200 "))
      token = got.substr(std::string_view(R"(200 {"token":")").size(), 43);
    co_return got;
  }
  // How many statements the database has run since this was last asked.
  std::size_t statements() {
    return kept.knows.log.size() - std::exchange(seen_, kept.knows.log.size());
  }

private:
  std::size_t seen_ = 0;
};

task<void> open_shop(network& net, scene& at, exec::open_scope& scope,
                     const std::function<task<void>(scene&)>& day) {
  struct closes {
    exec::open_scope& scope;
    ~closes() { scope.cancel(); }
  } const behind{scope};
  scope.start(at.database.serve(scope));
  scope.start(at.cache.serve(scope));
  std::string where = at.database.address(); // shop@[::1]:49152/shop
  where = where.substr(5, where.size() - 10);
  const std::string cache = at.cache.address();
  const shop::options asked{.listen = "127.0.0.1:8080",
                            .listen_tls = {},
                            .certificate = {},
                            .key = {},
                            .servers = {.postgres = where, .memcached = cache, .connections = 4}};
  io::cancel_source evening;
  co_await exec::with_scope([&](exec::open_scope& inner) -> task<void> {
    inner.start(shop::serve(net, asked, evening.token()));
    struct ends {
      io::cancel_source& it;
      ~ends() { it.request_cancel(); }
    } const then{evening};
    co_await day(at);
  });
}

// A day of the shop, from its opening to its end.
void with_shop(data& has, const std::function<task<void>(scene&)>& day, std::uint64_t seed = 1) {
  network net({.seed = seed, .in_pieces = seed != 1});
  net::run(net, [&](network& on) -> task<void> {
    scene at(on, has);
    co_await exec::with_scope(
        [&](exec::open_scope& scope) { return open_shop(on, at, scope, day); });
  });
}

// --- the days --------------------------------------------------------------------------------

task<void> buys(scene& at) {
  const std::string session = co_await at.sign_in();
  CHECK_EQ(session, R"(200 {"token":")" + at.token + R"(","expires_at":"2026-07-31T12:00:00Z"})");
  CHECK_EQ(at.token.size(), 43u);
  at.statements();

  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
  CHECK_EQ(at.statements(), 0u); // from the cache
  at.scheme = "bearer";
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");

  const std::string first = co_await at.get("/products?category=1");
  CHECK(first.starts_with(
      R"(200 {"products":[{"id":1,"name":"lamp 1","price_cents":100,"stock":5},{"id":2,)"));
  CHECK(first.ends_with(R"("stock":5}],"next":20})"));
  CHECK_EQ(
      co_await at.get("/products?category=1&after=20"),
      R"(200 {"products":[{"id":21,"name":"lamp 21","price_cents":2100,"stock":5}],"next":null})");
  CHECK_EQ(co_await at.get("/products?category=9"), R"(200 {"products":[],"next":null})");
  CHECK_EQ(co_await at.get("/products/2"),
           R"(200 {"id":2,"name":"lamp 2","description":"It \"shines\".\n",)"
           R"("price_cents":200,"stock":5})");
  CHECK_EQ(at.statements(), 4u);

  const std::string_view placed =
      R"({"id":1,"placed_at":"2026-07-01T12:00:00Z","total_cents":800,"lines":[)"
      R"({"product_id":2,"name":"lamp 2","quantity":1,"price_cents":200},)"
      R"({"product_id":3,"name":"lamp 3","quantity":2,"price_cents":300}]})";
  CHECK_EQ(co_await at.ask("POST", "/orders",
                           R"({"lines":[{"product_id":3,"quantity":2},)"
                           R"({"product_id":2,"quantity":1}]})"),
           "201 " + std::string(placed));
  CHECK_EQ(at.kept.lamps[3].stock, 3);
  CHECK_EQ(co_await at.get("/orders/1"), "200 " + std::string(placed));
  CHECK_EQ(co_await at.get("/orders"),
           R"(200 {"orders":[{"id":1,"placed_at":"2026-07-01T12:00:00Z","total_cents":800}]})");

  // It is nobody else's.
  (void)co_await at.sign_in("zoe@shop.test");
  CHECK_EQ(co_await at.get("/orders/1"), R"(404 {"error":"not_found"})");
  CHECK_EQ(co_await at.get("/orders"), R"(200 {"orders":[]})");
}

task<void> leaves(scene& at) {
  (void)co_await at.sign_in();
  CHECK_EQ(at.kept.sessions.size(), 1u);
  CHECK_EQ(co_await at.ask("POST", "/logout"), "204 ");
  CHECK_EQ(at.kept.sessions.size(), 0u);
  CHECK_EQ(co_await at.get("/me"), R"(401 {"error":"not_signed_in"})");
}

task<void> is_refused(scene& at) {
  constexpr std::string_view wrong = R"(401 {"error":"wrong_email_or_password"})";
  constexpr std::string_view bad = R"(400 {"error":"bad_request"})";
  constexpr std::string_view stranger = R"(401 {"error":"not_signed_in"})";
  CHECK_EQ(co_await at.sign_in("mia@shop.test", "lamp"), wrong);
  CHECK_EQ(co_await at.sign_in("nobody@shop.test"), wrong);
  CHECK_EQ(co_await at.sign_in("mia@shop.test", ""), wrong);
  CHECK_EQ(co_await at.ask("POST", "/login", "{}"), bad);
  CHECK_EQ(co_await at.sign_in("mia@shop.test\x5cu0000"), bad);
  // Who has no token learns nothing else.
  CHECK_EQ(co_await at.get("/products?category=x"), stranger);
  CHECK_EQ(co_await at.ask("POST", "/orders", "{}"), stranger);
  CHECK_EQ(co_await at.get("/cellar"), R"(404 {"error":"not_found"})");

  (void)co_await at.sign_in();
  for (const char* const path :
       {"/products", "/products?category=0", "/products?category=2147483648",
        "/products?category=1&after=-1", "/products?category=1&after=x",
        "/products?category=1&category=1", "/products?category=1&after=1&after=2", "/products/0",
        "/products/x", "/orders/9007199254740992"})
    CHECK_EQ(co_await at.get(path), bad);
  for (const char* const body :
       {"", "[]", R"({"lines":[]})", R"({"lines":[{"product_id":1,"quantity":0}]})",
        R"({"lines":[{"product_id":1,"quantity":101}]})",
        R"({"lines":[{"product_id":0,"quantity":1}]})",
        R"({"lines":[{"product_id":1,"quantity":1},{"product_id":1,"quantity":1}]})"})
    CHECK_EQ(co_await at.ask("POST", "/orders", body), bad);
  CHECK_EQ(co_await at.ask("POST", "/orders", std::string(16 * 1024 + 1, ' ')),
           R"(413 {"error":"too_large"})");
}

task<void> finds_too_few(scene& at) {
  (void)co_await at.sign_in();
  for (const char* const more :
       {R"({"product_id":2,"quantity":6})", R"({"product_id":99,"quantity":1})"}) {
    const std::string body =
        R"({"lines":[{"product_id":1,"quantity":1},)" + std::string(more) + "]}";
    CHECK_EQ(co_await at.ask("POST", "/orders", body), R"(409 {"error":"not_available"})");
    CHECK_EQ(at.kept.lamps[1].stock, 5);
  }
  CHECK_EQ(at.kept.orders.size(), 0u);
  CHECK_EQ(std::ranges::count(at.kept.knows.log, "commit"), 0);
}

task<void> goes_on_without_cache(scene& at) {
  at.cache.silent = true;
  (void)co_await at.sign_in();
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
}

task<void> forgets_in_the_cache(scene& at) {
  (void)co_await at.sign_in();
  at.cache.entries.clear();
  at.statements();
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
  CHECK_EQ(at.statements(), 1u);
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
  CHECK_EQ(at.statements(), 0u); // it has been put back
  REQUIRE(at.cache.entries.size() == 1);
  const auto& [key, copy] = *at.cache.entries.begin();
  CHECK_EQ(key.size(), 72u); // "session:" and the token's hash, not the token
  CHECK_EQ(copy.value, "1\n1785499200\nmia@shop.test\nMia");
  const time::duration left = copy.until - at.net.loop().now();
  CHECK(left >= 149_s);
  CHECK(left <= 300_s);
}

task<void> outlives_its_session(scene& at) {
  (void)co_await at.sign_in();
  // A copy whose time has passed, as after a clock was put right: the database knows better.
  auto& [key, copy] = *at.cache.entries.begin();
  copy.value = "1\n" + std::to_string(data::ordered_at) + "\nmia@shop.test\nMia";
  at.statements();
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
  CHECK_EQ(at.statements(), 1u);

  // The database's session ends in 100 seconds, and so does the copy.
  at.kept.sessions.begin()->second.second = data::ordered_at + 100;
  at.cache.entries.clear();
  const time::instant asked = at.net.loop().now();
  CHECK(co_await at.get("/me") != "");
  REQUIRE(at.cache.entries.size() == 1);
  const time::duration left = at.cache.entries.begin()->second.until - asked;
  CHECK(left > 95_s);
  CHECK(left <= 101_s);
}

// How long the shop waits for the next request on a connection.
task<void> waits_for_more(scene& at) {
  const auto here = io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));
  auto line = co_await at.net.connect({here, 8080});
  REQUIRE(line.has_value());
  std::string asks = "GET /me HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
  auto out = lease::borrow(std::as_writable_bytes(std::span(asks)));
  out.set_region(0, static_cast<std::uint32_t>(asks.size()));
  (void)co_await line->write(std::move(out), {}, io::write_option::flush);
  std::string answer;
  time::instant asked = at.net.loop().now();
  while (true) {
    std::string room(1000, '\0');
    const auto in = co_await line->read(lease::borrow(std::as_writable_bytes(std::span(room))));
    if (!in.status || in.buffer.size() == 0)
      break;
    answer.append(room, 0, in.buffer.size());
    asked = at.net.loop().now();
  }
  CHECK(answer.starts_with("HTTP/1.1 401 "));
  const time::duration open = at.net.loop().now() - asked;
  CHECK(open >= 120_s);
  CHECK(open < 125_s);
}

task<void> has_no_database(scene& at) {
  (void)co_await at.sign_in();
  at.kept.knows.on("select id, name, description, price_cents, stock from products where id = $1",
                   {{"id", int8}},
                   [](const auto&) { return reply::refuse("XX000", "the disk of db7 is broken"); });
  CHECK_EQ(co_await at.get("/products/2"), R"(503 {"error":"busy"})");
  CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
}

} // namespace

TEST_CASE("shop: a customer signs in, looks around and buys") {
  data has;
  with_shop(has, buys);
}
TEST_CASE("shop: the same over a network that cuts everything into pieces") {
  for (std::uint64_t seed = 2; seed < 6; ++seed) {
    data has;
    with_shop(has, buys, seed);
  }
}
TEST_CASE("shop: a token is worth nothing after the logout") {
  data has;
  with_shop(has, leaves);
}
TEST_CASE("shop: what is wrong is refused, and a stranger hears of nothing but the token") {
  data has;
  with_shop(has, is_refused);
}
TEST_CASE("shop: an order of which one line is not there takes nothing") {
  data has;
  with_shop(has, finds_too_few);
}
TEST_CASE("shop: a cache that says nothing makes it slower, and nothing else") {
  data has;
  with_shop(has, goes_on_without_cache);
}
TEST_CASE("shop: a session that the cache has forgotten comes from the database, once") {
  data has;
  with_shop(has, forgets_in_the_cache);
}
TEST_CASE("shop: no copy in the cache is good for longer than its session") {
  data has;
  with_shop(has, outlives_its_session);
}
TEST_CASE("shop: a connection on which nothing comes is closed after two minutes") {
  data has;
  with_shop(has, waits_for_more);
}
TEST_CASE("shop: a database in trouble is busy, and the client does not hear why") {
  data has;
  with_shop(has, has_no_database);
}
