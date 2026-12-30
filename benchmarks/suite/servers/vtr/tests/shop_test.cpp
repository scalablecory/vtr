// The shop with a made-up PostgreSQL, a made-up memcached and a made-up network: what a customer
// sees, and what each of the servers is asked. conformance.py has the whole contract, with real
// servers.
#include "../enough_connections.hpp"
#include "../shop.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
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
#include <vtr/net/every_core.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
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
    knows_the_world();
  }

  // TechEmpower's table: 10,000 rows whose numbers say which they are, until they are changed.
  std::map<std::int64_t, std::int64_t> changed;
  std::int64_t number_of(std::int64_t id) const {
    const auto it = changed.find(id);
    return it == changed.end() ? 100000 + id : it->second;
  }
  std::vector<std::pair<std::int64_t, std::string>> fortunes{
      {11, "<script>alert(\"it's\")</script>"}, {5, "a & b"}, {12, "フレームワーク"}, {2, "B"}};
  void knows_the_world() {
    knows.on("select id, message from fortune", {{"id", int4}, {"message", text}},
             [this](const auto&) {
               reply out;
               for (const auto& [id, message] : fortunes)
                 out.rows.push_back({whole_number(id, 4), message});
               return out;
             });
    for (const std::string_view table : {"world", "cachedworld"})
      knows.on("select id, randomnumber from " + std::string(table) + " where id = $1",
               {{"id", int4}, {"randomnumber", int4}}, [this](const auto& given) {
                 const std::int64_t id = given.whole(0);
                 if (id < 1 || id > 10000)
                   return reply{};
                 return reply::of({{whole_number(id, 4), whole_number(number_of(id), 4)}});
               });
    knows.on("with locked as ( "
             "select id from world where id = any($1::int[]) order by id for no key update "
             ") update world w set randomnumber = n.number "
             "from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id) "
             "where w.id = n.id",
             {}, [this](const auto& given) {
               const auto ids = list(given.text(0)), numbers = list(given.text(1));
               for (std::size_t i = 0; i < ids.size(); ++i)
                 changed[ids[i]] = numbers[i];
               return reply::done("UPDATE " + std::to_string(ids.size()));
             });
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
  scene(network& on, data& has) : net(on), database(on, has.knows), cache(on), kept(has) {
    for (int i = 0; i < 4; ++i)
      web.emplace_back(on);
  }

  network& net;
  postgres::testing::database_server<network> database;
  memcached::testing::cache_server<network> cache;
  // Each keeps a connection, and the core with the fewest gets the next: so the shop's cores have
  // one each when all have asked.
  std::deque<web::client<network, network::resolver_type>> web;
  std::size_t device = 0; // which of them asks
  data& kept;
  std::string scheme = "Bearer", token;

  // The status and the body: "200 {...}".
  task<std::string> ask(std::string method, std::string path, std::string body = {}) {
    const std::string bearer = scheme + " " + token;
    const http::field with[] = {{"Authorization", bearer}, {"Content-Type", "application/json"}};
    const std::string address = "http://127.0.0.1:8080" + path;
    auto got = co_await web[device].request(method, address, std::string_view(body),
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

using a_day = std::function<task<void>(scene&)>;

// What goes on outside of the shop: its two servers, and the customer once it is open.
task<void> outside(scene& at, const a_day& day) {
  co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
    struct evening {
      scene& at;
      exec::open_scope& scope;
      ~evening() {
        at.net.press_ctrl_c();
        scope.cancel();
      }
    } const then{at, scope};
    scope.start(at.database.serve(scope));
    scope.start(at.cache.serve(scope));
    (void)co_await at.net.loop().sleep_for(10_ms);
    co_await day(at);
  });
}

struct weather {
  std::uint64_t seed = 1; // any but 1: a network that cuts everything into pieces
  std::size_t cores = 1;
  std::function<void(net::testing::made_up_cores&)> on_cores = [](auto&) {};
};
const auto opens = [](auto& net, auto&... all) { return shop::serve(net, all...); };

// A day of the shop, from its opening to its end.
template <class Program = decltype(opens)>
void with_shop(data& has, const a_day& day, const weather& in = {},
               const Program& program = opens) {
  network net({.seed = in.seed, .in_pieces = in.seed != 1});
  scene at(net, has);
  std::string where = at.database.address(); // shop@[::1]:49152/shop
  where = where.substr(5, where.size() - 10);
  const std::string cache = at.cache.address();
  const shop::options asked{.listen = "127.0.0.1:8080",
                            .listen_tls = {},
                            .listen_h2c = {},
                            .certificate = {},
                            .key = {},
                            .servers = {.postgres = where, .memcached = cache, .connections = 4}};
  shop::post_office others;
  shop::techempower::cached_worlds rows;
  net::testing::made_up_cores cores(net, in.cores);
  in.on_cores(cores);
  REQUIRE(net.loop().spawn(outside(at, day)));
  cores.run(program, net::one_each<shop::services>(asked.servers), others, rows, asked);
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

// The ids in an answer of rows, when it is written as it has to be and has the numbers that the
// table has now.
std::optional<std::vector<std::int64_t>> rows_in(const std::string& answer, const data& kept) {
  constexpr std::string_view before = R"({"id":)";
  std::vector<std::int64_t> ids;
  std::string same = "200 [";
  for (std::size_t at = answer.find(before); at != std::string::npos;
       at = answer.find(before, at + 1)) {
    ids.push_back(std::stoll(answer.substr(at + before.size())));
    same += (ids.size() == 1 ? "" : ",") + std::string(before) + std::to_string(ids.back()) +
            R"(,"randomNumber":)" + std::to_string(kept.number_of(ids.back())) + "}";
  }
  if (answer != same + "]")
    return std::nullopt;
  return ids;
}

task<void> answers_the_tests(scene& at) { // without a token
  CHECK_EQ(co_await at.get("/plaintext"), "200 Hello, World!");
  CHECK_EQ(co_await at.get("/json"), R"(200 {"message":"Hello, World!"})");
  CHECK_EQ(at.statements(), 0u);
  const std::string one = co_await at.get("/db");
  const auto its_id = rows_in("200 [" + one.substr(4) + "]", at.kept);
  REQUIRE(its_id.has_value());
  CHECK_EQ(its_id->size(), 1u);
  CHECK_EQ(at.statements(), 1u);

  const std::string nines(30, '9');
  const std::pair<std::string, std::size_t> counts[] = {{"", 1},
                                                        {"?queries=", 1},
                                                        {"?queries=x", 1},
                                                        {"?queries=0", 1},
                                                        {"?queries=-7", 1},
                                                        {"?queries=1.5", 1},
                                                        {"?queries=2", 2},
                                                        {"?queries=20", 20},
                                                        {"?queries=500", 500},
                                                        {"?queries=501", 500},
                                                        {"?queries=" + nines, 500},
                                                        {"?queries=-" + nines, 1},
                                                        {"?queries=" + nines + "x", 1}};
  for (const auto& [asked, count] : counts) {
    const auto read = rows_in(co_await at.get("/queries" + asked), at.kept);
    REQUIRE(read.has_value());
    CHECK_EQ(read->size(), count);
    CHECK_EQ(at.statements(), count); // one for each row
    CHECK(at.kept.changed.empty());

    auto written = rows_in(co_await at.get("/updates" + asked), at.kept);
    REQUIRE(written.has_value());
    CHECK_EQ(written->size(), count);
    CHECK_EQ(at.statements(), count + 1);
    std::ranges::sort(*written);
    CHECK(std::ranges::adjacent_find(*written) == written->end()); // no row twice
    CHECK_EQ(at.kept.changed.size(), count);
    for (const auto& [id, number] : std::exchange(at.kept.changed, {}))
      CHECK(number >= 1 && number <= 10000);
  }
}

task<void> shows_the_fortunes(scene& at) {
  const std::string before = "200 <!DOCTYPE html><html><head><title>Fortunes</title></head><body>"
                             "<table><tr><th>id</th><th>message</th></tr>",
                    behind = "</table></body></html>",
                    added = "<tr><td>0</td><td>Additional fortune added at request time.</td></tr>";
  CHECK_EQ(co_await at.get("/fortunes"),
           before +
               "<tr><td>11</td><td>&lt;script&gt;alert(&quot;it&#39;s&quot;)&lt;/script&gt;</td>"
               "</tr>" +
               added +
               "<tr><td>2</td><td>B</td></tr><tr><td>5</td><td>a &amp; b</td></tr>"
               "<tr><td>12</td><td>フレームワーク</td></tr>" +
               behind);
  CHECK_EQ(at.statements(), 1u);
  at.kept.fortunes = {{7, "new"}}; // nothing is kept
  CHECK_EQ(co_await at.get("/fortunes"),
           before + added + "<tr><td>7</td><td>new</td></tr>" + behind);
  at.kept.fortunes.clear();
  CHECK_EQ(co_await at.get("/fortunes"), before + added + behind);
}

task<void> remembers_the_rows(scene& at) {
  std::size_t statements = 0;
  for (int i = 0; i < 20; ++i) {
    const auto some = rows_in(co_await at.get("/cached-queries?count=500"), at.kept);
    REQUIRE(some.has_value()); // each with its own number, whether it was here or read
    CHECK_EQ(some->size(), 500u);
    statements += at.statements();
  }
  CHECK(statements > 6000); // of 10,000 draws some 6,320 differ, and one request may draw a row
  CHECK(statements < 6800); // twice before it has it
  at.device = 1;            // another core
  const auto there = rows_in(co_await at.get("/cached-queries?count=500"), at.kept);
  REQUIRE(there.has_value());
  CHECK_EQ(there->size(), 500u);
  CHECK(at.statements() < 300); // some 184, and 500 if it had rows of its own
  const auto one = rows_in(co_await at.get("/cached-queries?queries=5"), at.kept);
  REQUIRE(one.has_value());
  CHECK_EQ(one->size(), 1u);
}

task<void> draws_from_all(scene& at) {
  std::vector<std::int64_t> ids;
  for (int i = 0; i < 10; ++i) {
    const auto some = rows_in(co_await at.get("/queries?queries=500"), at.kept);
    REQUIRE(some.has_value());
    ids.insert(ids.end(), some->begin(), some->end());
  }
  std::ranges::sort(ids);
  CHECK(ids.front() < 100);
  CHECK(ids.back() > 9900);
  ids.erase(std::ranges::unique(ids).begin(), ids.end());
  CHECK(ids.size() > 3500); // of 5,000 draws about 3,935 differ
}

task<void> has_no_world(scene& at) {
  // Every fifth statement fails, and the others of its request with it.
  at.kept.knows.on("select id, randomnumber from world where id = $1",
                   {{"id", int4}, {"randomnumber", int4}}, [asked = 0](const auto& given) mutable {
                     if (++asked % 5 == 0)
                       return reply::refuse("XX000", "the disk of db7 is broken");
                     return reply::of({{whole_number(given.whole(0), 4), whole_number(1, 4)}});
                   });
  for (const char* const path : {"/queries?queries=20", "/updates?queries=20"})
    CHECK_EQ(co_await at.get(path), R"(503 {"error":"busy"})");
  CHECK(at.kept.changed.empty());
  CHECK(at.kept.knows.log.size() >= 40);
  CHECK((co_await at.get("/queries?queries=4")).starts_with("200 "));
}

task<void> is_known_everywhere(scene& at) {
  (void)co_await at.sign_in();
  for (at.device = 0; at.device < 3; ++at.device)
    CHECK_EQ(co_await at.get("/me"), R"(200 {"id":1,"name":"Mia","email":"mia@shop.test"})");
  at.device = 1;
  CHECK_EQ(co_await at.ask("POST", "/logout"), "204 ");
  for (at.device = 0; at.device < 3; ++at.device)
    CHECK_EQ(co_await at.get("/me"), R"(401 {"error":"not_signed_in"})");
}

// The number behind this name in the counters.
std::uint64_t number_in(const std::string& counters, std::string_view name) {
  const std::size_t at = counters.find(name);
  REQUIRE(at != std::string::npos);
  return std::stoull(counters.substr(at + name.size()));
}
constexpr std::string_view postgres_open = R"("postgres":{"open":)";
constexpr std::string_view memcached_open = R"("memcached":{"open":)";

task<void> counts_all_cores(scene& at) {
  (void)co_await at.sign_in();
  // One core after the other opens its connections.
  for (at.device = 0; at.device < 3; ++at.device) {
    CHECK((co_await at.get("/products/1")).starts_with("200 "));
    const std::string all = co_await at.get("/counters");
    CHECK(all.starts_with("200 "));
    CHECK_EQ(number_in(all, memcached_open), at.device + 1);
    CHECK(number_in(all, postgres_open) >= at.device + 1);
  }
  // So many statements at once that each core opens all that it may.
  const auto looks = [&](std::size_t i) -> task<void> {
    at.device = i % 3; // read as the question is asked, before another can change it
    CHECK((co_await at.get("/products/1")).starts_with("200 "));
  };
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (std::size_t i = 0; i < 60; ++i)
      scope.start(looks(i));
  });
  at.device = 0;
  const std::string first = co_await at.get("/counters");
  CHECK_EQ(number_in(first, memcached_open), 3u);
  CHECK_EQ(number_in(first, postgres_open), 4u); // the shop's, not each core's
  for (at.device = 1; at.device < 3; ++at.device)
    CHECK_EQ(co_await at.get("/counters"), first);

  // Many ask at once, at one core and at different ones, and while another's answers come.
  std::vector<std::string> got;
  const auto one = [&](std::size_t i) -> task<void> {
    web::client<network, network::resolver_type>& from = at.web[i % 3];
    for (std::size_t time = 0; time < 20; ++time) {
      (void)co_await at.net.loop().sleep_for(time::microseconds(static_cast<int>(7 * i * time)));
      auto answer = co_await from.request("GET", "http://127.0.0.1:8080/counters", {}, {});
      got.emplace_back(co_await answer.text());
    }
  };
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (std::size_t i = 0; i < 12; ++i)
      scope.start(one(i));
  });
  CHECK_EQ(got.size(), 240u);
  for (const std::string& each : got)
    CHECK_EQ("200 " + each, first);
}

task<void> waits_for_the_last_core(scene& at) {
  CHECK_EQ(co_await at.get("/counters"), R"(503 {"error":"busy"})");
  (void)co_await at.net.loop().sleep_for(6_s);
  CHECK((co_await at.get("/counters")).starts_with("200 "));
}

task<void> hears_nothing_of_a_core(scene& at) {
  for (int i = 0; i < 2; ++i) {
    const time::instant begun = at.net.loop().now();
    CHECK_EQ(co_await at.get("/counters"), R"(503 {"error":"busy"})");
    const time::duration took = at.net.loop().now() - begun;
    CHECK(took >= 1_s);
    CHECK(took < 1100_ms);
  }

  // Many at once do not wait for one another.
  int busy = 0;
  const auto one = [&]() -> task<void> {
    busy += co_await at.get("/counters") == R"(503 {"error":"busy"})" ? 1 : 0;
  };
  const time::instant begun = at.net.loop().now();
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (int i = 0; i < 20; ++i)
      scope.start(one());
  });
  CHECK_EQ(busy, 20);
  CHECK(at.net.loop().now() - begun < 1100_ms);
}

// The day ends a tenth of a second after somebody asked for the counters.
task<void> goes_home_early(scene& at, std::optional<time::duration>& waited) {
  REQUIRE(at.net.loop().spawn([](scene& in, std::optional<time::duration>& took) -> task<void> {
    const time::instant begun = in.net.loop().now();
    CHECK_EQ(co_await in.get("/counters"), R"(503 {"error":"busy"})");
    took = in.net.loop().now() - begun;
  }(at, waited)));
  (void)co_await at.net.loop().sleep_for(100_ms);
}

// The first core is the shop, and the others have a box out of which they take nothing.
const auto one_serves = [](auto& net, auto& with, auto& others, auto& rows,
                           const auto& asked) -> task<void> {
  if (net.core().first()) {
    co_await shop::serve(net, with, others, rows, asked);
    co_return;
  }
  shop::letter_box unread(net);
  others.with([&](auto& boxes) { boxes.emplace(net.core().index(), unread.make_sender()); });
  (void)co_await net.ctrl_c();
};

// Of the second core, which answers the first question together with the second one, and with
// numbers that nobody should see.
task<void> answers_too_late(auto& net, shop::post_office& others) {
  shop::letter_box box(net);
  others.with([&](auto& boxes) { boxes.emplace(1, box.make_sender()); });
  auto first = co_await box.receive();
  auto second = co_await box.receive();
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  first->answer = {{100, 100, 100, 100}, {100, 100, 100, 100}, {}};
  second->answer = {{7, 11, 13, 17}, {5, 19, 23, 29}, {}};
  others.with([&](auto& boxes) {
    for (const shop::letter& each : {*first, *second})
      (void)boxes.at(0).try_send(each);
  });
  (void)co_await net.ctrl_c();
}
task<void> hears_two_answers(scene& at) {
  CHECK_EQ(co_await at.get("/counters"), R"(503 {"error":"busy"})");
  // The first core has not used either server yet.
  CHECK_EQ(co_await at.get("/counters"),
           R"(200 {"postgres":{"open":7,"behind":11,"waited":13,"waited_ns":17},)"
           R"("memcached":{"open":5,"behind":19,"waited":23,"waited_ns":29},"busy_ns":[]})");
}

// Two at the first core, each of which asks again as soon as it knows.
task<void> asks_and_asks(auto& net, shop::services& with, shop::post_office& others) {
  const shop::connection_counters each{1, 2, 3, 4};
  const auto answer = [&](io::cancel_token stop) {
    return with.counting.answer(others, [&] { return shop::counters{each, each, {}}; }, stop);
  };
  int right = 0;
  const auto ask = [&]() -> task<void> {
    (void)co_await net.loop().sleep_for(1_ms); // the other has begun
    for (int i = 0; i < 20; ++i) {
      const shop::counters all = co_await with.counting.of_all(others, {each, each, {}});
      right += all.postgres.open == 2 && all.memcached.waited_ns == 8 ? 1 : 0;
    }
  };
  co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
    scope.start(answer(net.core().stop()));
    if (net.core().first()) {
      scope.start(ask());
      scope.start(ask());
    }
    (void)co_await net.ctrl_c();
    scope.cancel();
  });
  if (net.core().first())
    CHECK_EQ(right, 40);
}
task<void> looks_on(scene& at) { (void)co_await at.net.loop().sleep_for(5_s); }

} // namespace

TEST_CASE("shop: a customer signs in, looks around and buys") {
  data has;
  with_shop(has, buys);
}
TEST_CASE("shop: the same over a network that cuts everything into pieces") {
  for (std::uint64_t seed = 2; seed < 6; ++seed) {
    data has;
    with_shop(has, buys, {.seed = seed, .cores = seed % 3 + 1});
  }
}
TEST_CASE("shop: all cores are one shop, also for who comes in on one and leaves on another") {
  data has;
  with_shop(has, is_known_everywhere, {.cores = 3});
}
TEST_CASE("shop: the counters are those of all cores, whichever is asked") {
  data has;
  with_shop(has, counts_all_cores, {.cores = 3});
}
TEST_CASE("shop: a core that has not begun is missed, and no sum is given without it") {
  data has;
  with_shop(has, waits_for_the_last_core,
            {.cores = 3, .on_cores = [](auto& cores) { cores.starts_late(1, 5_s); }});
}
TEST_CASE("shop: so is one that does not answer, for a second") {
  data has;
  with_shop(has, hears_nothing_of_a_core, {.cores = 2}, one_serves);
}
TEST_CASE("shop: a stop does not wait for a core that does not answer") {
  data has;
  std::optional<time::duration> waited;
  with_shop(has, [&](scene& at) { return goes_home_early(at, waited); }, {.cores = 2}, one_serves);
  REQUIRE(waited.has_value());
  CHECK(*waited >= 100_ms);
  CHECK(*waited < 200_ms);
}
TEST_CASE("shop: an answer that comes too late is not taken for one to the next question") {
  data has;
  with_shop(has, hears_two_answers, {.cores = 2},
            [](auto& net, auto& with, auto& others, auto& rows, const auto& asked) -> task<void> {
              return net.core().first() ? shop::serve(net, with, others, rows, asked)
                                        : answers_too_late(net, others);
            });
}
TEST_CASE("shop: two who ask one core for the counters at once each get a whole sum") {
  data has;
  with_shop(has, looks_on, {.cores = 2},
            [](auto& net, auto& with, auto& others, auto&, const auto&) -> task<void> {
              return asks_and_asks(net, with, others);
            });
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
TEST_CASE("shop: the tests of TechEmpower read and write as many rows as they are asked for") {
  data has;
  with_shop(has, answers_the_tests);
}
TEST_CASE("shop: the rows of the tests are drawn from the whole table") {
  data has;
  with_shop(has, draws_from_all);
}
TEST_CASE("shop: a row that one core has read is found by all, and is read once") {
  data has;
  with_shop(has, remembers_the_rows, {.cores = 2});
}
TEST_CASE("shop: of the rows in memory the one that nobody asked for longest makes room") {
  struct row {
    std::int32_t id, number;
  };
  shop::techempower::recent_rows<row, 3> rows;
  const auto known = [&](std::vector<std::int32_t> ids) {
    std::string out;
    rows.look_up(
        ids, [&](const row& it) { out += std::to_string(it.number) + " "; },
        [&](std::int32_t id) { out += "no " + std::to_string(id) + " "; });
    return out;
  };
  CHECK_EQ(known({1}), "no 1 ");
  rows.keep(std::vector<row>{{1, 10}, {2, 20}, {3, 30}});
  CHECK_EQ(known({1}), "10 ");
  rows.keep(std::vector<row>{{4, 40}, {4, 41}});
  CHECK_EQ(known({1, 2, 3, 4}), "10 no 2 30 40 ");
  rows.keep(std::vector<row>{{5, 50}, {6, 60}});
  CHECK_EQ(known({1, 3, 4, 5, 6}), "no 1 no 3 40 50 60 ");
}
TEST_CASE("shop: the rows in memory are those that a plain list of the latest would have") {
  struct row {
    std::int32_t id, number;
  };
  constexpr std::size_t most = 21;
  shop::techempower::recent_rows<row, most> rows;
  std::deque<row> latest; // the newest first
  std::uint32_t dice = 1;
  std::size_t wrong = 0, had = 0;
  for (std::int32_t turn = 0; turn < 100'000; ++turn) {
    dice = dice * 1'664'525 + 1'013'904'223;
    const auto id = static_cast<std::int32_t>((dice >> 16) % 60);
    const auto at = std::ranges::find(latest, id, &row::id);
    const std::int32_t expected = at == latest.end() ? -1 : at->number;
    std::int32_t found = -1;
    rows.look_up(std::array{id}, [&](const row& it) { found = it.number; }, [](std::int32_t) {});
    wrong += found != expected ? 1 : 0;
    had += found != -1 ? 1 : 0;
    row asked{id, turn};
    if (at != latest.end()) {
      asked = *at;
      latest.erase(at);
    } else {
      rows.keep(std::array{asked});
      if (latest.size() == most)
        latest.pop_back();
    }
    latest.push_front(asked);
  }
  CHECK_EQ(wrong, 0U);
  CHECK(had > 30'000 && had < 40'000); // 21 of 60
}
TEST_CASE("shop: the page of fortunes is sorted and escaped, and read anew each time") {
  data has;
  with_shop(has, shows_the_fortunes);
}
TEST_CASE("shop: a test of which one row fails is busy, and writes nothing") {
  data has;
  with_shop(has, has_no_world);
}
TEST_CASE("shop: fewer connections than processors are refused, with what to do") {
  CHECK_EQ(shop::too_few_connections(4, 8),
           "--connections 4 is fewer than its 8 processors: give at least 8, or start it with "
           "fewer, as in: taskset -c 0-3 shop ...");
  CHECK_EQ(shop::too_few_connections(8, 8), "");
  CHECK_EQ(shop::too_few_connections(9, 8), "");
}
TEST_CASE("shop: a database in trouble is busy, and the client does not hear why") {
  data has;
  with_shop(has, has_no_database);
}
