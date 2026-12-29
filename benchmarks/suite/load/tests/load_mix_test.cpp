// The scenarios as a run asks for them, by each protocol: on virtual time, of a server that works
// out each answer from the words of the request that came, and knows whose token it is.
#include "../probe.hpp"
#include "http3_runs.hpp"
#include "little_shop.hpp"
#include "stub_http2.hpp"
#include "stub_server.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::testing::asked_for;
using load::testing::behaviour;
using load::testing::ends_of;
using load::testing::has;
using load::testing::http2_behaviour;
using load::testing::http2_served;
using load::testing::http3_behaviour;
using load::testing::http3_reply;
using load::testing::http3_served;
using load::testing::network;
using load::testing::served;
using load::testing::stream_answer;

namespace {

constexpr std::uint16_t port = 8080;

// Who has which token, and whether it is a cold one.
struct customer {
  unsigned id = 0;
  bool cold = false;
};
std::map<std::string, customer> all_customers() {
  std::map<std::string, customer> out;
  const auto who = load::make_scenario({.name = "me"});
  load::request_text text;
  // Their sessions are 1 to 10,000; of the cold ones those that a run here can reach.
  for (const bool cold : {false, true})
    for (std::uint32_t session = 1; session <= (cold ? 20'000U : 10'000U); ++session) {
      who->write({.session = session, .cold = cold}, text);
      out["Bearer " + text.token] = {1 + (session - 1) % 10'000, cold};
    }
  return out;
}

// The shop behind each of the servers.
class shopkeeper {
public:
  little::answer ask(const asked_for& what) {
    static const std::map<std::string, customer> customers = all_customers();
    ++requests;
    ++of[what.method + " " + what.path.substr(0, what.path.find_first_of("?", 1))];
    if (what.body.empty() == (what.type == "application/json") && what.path != "/logout")
      return {415, ""};
    unsigned who = 0;
    if (what.path != "/login") {
      const auto its = customers.find(what.authorization);
      if (its == customers.end())
        return {401, "{\"error\":\"unauthorized\"}"};
      who = its->second.id;
      if (its->second.cold)
        ++(used_.insert(what.authorization).second ? cold : cold_twice);
      if (what.method == "POST" && what.path == "/orders")
        buyers += who;
    } else if (!what.authorization.empty()) {
      return {400, ""};
    }
    if (what.method == "POST" && what.path == "/orders" &&
        !orders_.insert(what.authorization + what.body).second)
      ++orders_twice;
    return shop_.ask({.method = what.method, .path = what.path, .token = {}, .body = what.body},
                     who);
  }
  std::string by_http1(const asked_for& what) {
    const little::answer out = ask(what);
    return "HTTP/1.1 " + std::to_string(out.status) + " X\r\n" +
           (out.status == 204
                ? "\r\n"
                : "Content-Length: " + std::to_string(out.content.size()) + "\r\n\r\n") +
           out.content;
  }
  stream_answer by_stream(const asked_for& what) {
    little::answer out = ask(what);
    return {.status = std::to_string(out.status), .content = std::move(out.content)};
  }

  std::uint64_t requests = 0;
  std::map<std::string, std::uint64_t> of; // the requests by method and path, without its query
  std::uint64_t cold = 0, cold_twice = 0;  // cold sessions, and those that came again
  std::uint64_t buyers = 0;                // the numbers of the customers of orders, added up
  std::uint64_t orders_twice = 0;          // the same order of the same customer

private:
  little::shop shop_;
  std::set<std::string> used_, orders_; // cold tokens, and orders with their customers' tokens
};

// A run of a scenario: 100 ms, and then 2 s that are measured. With several requests at once it is
// as much shorter, so that it has as many, about 8,000 when each takes 1 ms.
struct mix {
  std::unique_ptr<load::scenario> all;
  load::right_answer right;
  load::part part;

  explicit mix(std::string_view name, std::size_t at_once = 1)
      : mix(name, at_once, 2_s / static_cast<std::int64_t>(at_once)) {}
  mix(std::string_view name, std::size_t at_once, time::duration measured)
      : all(load::make_scenario({.name = std::string(name)})) {
    right.of = all.get();
    part.to = io::ipv6_endpoint(io::ipv6_address::loopback(), port);
    part.page.host = "localhost";
    part.page.authority = "localhost:8080";
    part.right = &right;
    part.seed = 7;
    part.connections = 4;
    part.at_once = at_once;
    part.settles = 100_ms / static_cast<std::int64_t>(at_once);
    part.measured = measured;
  }
  mix(const mix&) = delete; // `part` points into it
  mix& operator=(const mix&) = delete;
};

template <class Wire>
task<load::tally> only_load(network& net, load::part what, double rate) {
  load::arrivals due(rate > 0 ? rate : 1, 1, 1);
  if (rate > 0)
    what.due = &due;
  load::worker<network, Wire> work(net, std::move(what));
  auto line = [&] { return load::testing::now_of(net); };
  co_return co_await work.run(line);
}
task<load::tally> beside(network& net, const load::part& what, const behaviour& how, served& seen,
                         double rate, exec::open_scope& scope) {
  scope.start(load::testing::serve_all(net, port, how, seen, scope));
  load::tally told = co_await only_load<load::http1>(net, what, rate);
  scope.cancel();
  co_return told;
}
task<load::tally> beside(network& net, const load::part& what, const http2_behaviour& how,
                         http2_served& seen, double rate, exec::open_scope& scope) {
  scope.start(load::testing::serve_http2(net, port, how, seen, scope));
  load::tally told = co_await only_load<load::http2>(net, what, rate);
  scope.cancel();
  co_return told;
}
template <class How, class Seen>
task<load::tally> measure(network& net, const load::part& what, const How& how, Seen& seen,
                          double rate) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return beside(net, what, how, seen, rate, scope); });
}
template <class How, class Seen>
load::tally run(const mix& what, const How& how, Seen& seen, double rate = 0) {
  network net;
  return net::run(net, [&](network& on) { return measure(on, what.part, how, seen, rate); });
}

behaviour http1_shop(shopkeeper& shop) {
  behaviour how;
  how.reply = [&shop](const asked_for& what) { return shop.by_http1(what); };
  return how;
}
http2_behaviour http2_shop(shopkeeper& shop) {
  http2_behaviour how;
  how.reply = [&shop](const asked_for& what) { return shop.by_stream(what); };
  return how;
}

const load::call_tally& of_call(const load::tally& told, std::string_view name) {
  const auto at = std::find_if(told.calls.begin(), told.calls.end(),
                               [&](const load::call_tally& each) { return each.name == name; });
  REQUIRE(at != told.calls.end());
  return *at;
}
// Every request had its right answer, and they are those of the calls together.
void all_right(const load::tally& told, const shopkeeper& shop) {
  CHECK(told.asked > 1000);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.unanswered, 0u);
  CHECK_EQ(shop.cold_twice, 0u);
  CHECK_EQ(shop.orders_twice, 0u);
  std::uint64_t done = 0, in_histograms = 0;
  for (const load::call_tally& each : told.calls) {
    done += each.done_in_time;
    in_histograms += each.latency.count();
    CHECK_EQ(each.not_right, 0u);
  }
  CHECK_EQ(done, told.done_in_time);
  CHECK_EQ(in_histograms, told.right);
}

} // namespace

TEST_CASE("load: the shop's mix by HTTP/1.1 gets the right answer to every call") {
  shopkeeper shop;
  served seen;
  const load::tally told = run(mix("browse"), http1_shop(shop), seen);
  all_right(told, shop);
  CHECK_EQ(told.calls.size(), 6u);
  CHECK(!told.waited_for_acts);
  // 40, 30 and 5 of 100, of about 8,000.
  const double all = static_cast<double>(told.done_in_time);
  const auto share = [&](std::string_view name) {
    return static_cast<double>(of_call(told, name).done_in_time) / all;
  };
  CHECK(load::testing::near(share("GET /products"), 0.40, 0.03));
  CHECK(load::testing::near(share("GET /products/{id}"), 0.30, 0.03));
  CHECK(load::testing::near(share("POST /orders"), 0.05, 0.015));
  CHECK(load::testing::near(load::testing::ms(of_call(told, "POST /orders").latency.within(500)), 1,
                            0.02));
}

TEST_CASE("load: another seed asks for other pages, and the same one for the same") {
  shopkeeper shop;
  const auto first = [&](std::uint64_t seed) {
    mix what("product");
    what.part.connections = 1;
    what.part.seed = seed;
    std::string paths;
    behaviour how;
    how.reply = [&](const asked_for& asked) {
      paths += asked.path + "\n";
      return shop.by_http1(asked);
    };
    served seen;
    (void)run(what, how, seen);
    return paths;
  };
  const std::string one = first(1);
  CHECK(one == first(1));
  CHECK(one != first(2));
}

TEST_CASE("load: a request that acts has its connection of HTTP/1.1 alone") {
  shopkeeper shop; // the requests wait for each other, so these runs are not shorter
  served seen;
  const load::tally told = run(mix("browse", 8, 2_s), http1_shop(shop), seen);
  all_right(told, shop);
  CHECK(shop.of["POST /orders"] > 100);
  CHECK_EQ(seen.posts_beside, 0u);
  CHECK(seen.most_waiting > 4); // the others go together
  CHECK(told.waited_for_acts);

  // With nothing but such requests one goes after the other, and at a rate too.
  shopkeeper late;
  served orders;
  const load::tally alone = run(mix("buy", 8, 2_s), http1_shop(late), orders);
  all_right(alone, late);
  CHECK_EQ(orders.most_waiting, 1u);
  shopkeeper third;
  served slowly;
  mix one("buy", 8, 2_s);
  one.part.connections = 2;
  const load::tally paced = run(one, http1_shop(third), slowly, 1500);
  all_right(paced, third);
  CHECK_EQ(slowly.most_waiting, 1u);
}

TEST_CASE("load: a request that acts is never sent twice, and one that does not is") {
  shopkeeper shop;
  behaviour how = http1_shop(shop);
  how.drops_each = 10;
  served seen;
  const load::tally told = run(mix("buy"), how, seen);
  CHECK(told.lost > 100);
  CHECK_EQ(told.dropped, 0u);
  CHECK_EQ(told.right + told.lost, told.asked);
  CHECK_EQ(of_call(told, "POST /orders").not_right, told.lost);
  CHECK_EQ(shop.orders_twice, 0u);

  shopkeeper pages;
  how = http1_shop(pages);
  how.drops_each = 10;
  served again;
  const load::tally read = run(mix("product"), how, again);
  CHECK(read.dropped > 100);
  CHECK_EQ(read.lost, 0u);
  CHECK_EQ(read.right, read.asked);
}

TEST_CASE("load: what is on its way when a warm-up is enough may still be done, and is told") {
  shopkeeper shop;
  const std::atomic<bool> enough = true; // so it ends when the measured time would begin
  mix what("buy");
  what.part.enough = &enough;
  served seen;
  const load::tally told = run(what, http1_shop(shop), seen);
  CHECK(shop.requests > 100);
  CHECK_EQ(told.left_open(), 4u); // one on each connection
}

TEST_CASE("load: an order for a connection that the server has said to end goes out on the next") {
  shopkeeper shop;
  behaviour how;
  how.answers_each = 10;
  how.reply = [&shop](const asked_for& what) {
    std::string text = shop.by_http1(what);
    if (shop.requests % 10 == 0) // the last one on its connection
      text.insert(text.find("\r\n") + 2, "Connection: close\r\n");
    return text;
  };
  mix what("buy");
  what.part.connections = 1;
  served seen;
  const load::tally told = run(what, how, seen);
  CHECK(told.sent_again > 100);
  CHECK_EQ(told.lost, 0u);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(shop.orders_twice, 0u);
}

TEST_CASE("load: the shop's mix by HTTP/2 has many calls at once on a connection") {
  shopkeeper shop;
  http2_served seen;
  const load::tally told = run(mix("browse", 20), http2_shop(shop), seen);
  all_right(told, shop);
  CHECK_EQ(seen.most_open, 20u);
  CHECK(seen.bodies > 100);
  CHECK_EQ(seen.bodies, shop.of["POST /orders"]);
  CHECK(!told.waited_for_acts);
}

TEST_CASE("load: a sign-in and a sign-out are calls as the others") {
  shopkeeper shop;
  http2_served seen;
  const load::tally in = run(mix("login", 3), http2_shop(shop), seen);
  all_right(in, shop);
  CHECK_EQ(shop.of["POST /login"], shop.requests);
  shopkeeper other;
  const load::tally out = run(mix("logout", 2), http2_shop(other), seen);
  all_right(out, other);
  CHECK_EQ(other.of["POST /logout"], other.requests);
}

TEST_CASE("load: a body that the server's window holds back goes on when it may") {
  shopkeeper shop;
  http2_behaviour how = http2_shop(shop);
  how.window = 40;
  http2_served seen;
  const load::tally told = run(mix("buy", 5), how, seen);
  all_right(told, shop);
  CHECK_EQ(seen.bodies, shop.requests);

  // With more at once they stand in line for the server's window, and not for this program.
  shopkeeper other;
  how = http2_shop(other);
  how.window = 40;
  const load::tally many = run(mix("buy", 20), how, seen);
  all_right(many, other);
  CHECK(load::testing::ms(many.latency.within(500)) > 3); // each has 1 ms when none is before it
  CHECK(load::testing::ms(many.lateness.most()) < 0.05);
}

TEST_CASE("load: an answer of another success is no right one") {
  shopkeeper shop;
  behaviour how;
  how.reply = [&](const asked_for& what) {
    std::string out = shop.by_http1(what);
    if (what.method == "POST")
      out.replace(out.find("201"), 3, "200");
    return out;
  };
  served seen;
  const load::tally told = run(mix("buy"), how, seen);
  CHECK(told.wrong_status > 1000);
  CHECK_EQ(told.wrong_status, told.asked);
  CHECK_EQ(told.other_status, 200);
  CHECK(told.left_open() <= 8); // the server is done with the others
}

TEST_CASE("load: an order that crosses with the end of an idle connection is told by itself") {
  mix what("buy");
  what.part.connections = 1;
  what.part.measured = 400_s;
  shopkeeper shop;
  behaviour how = http1_shop(shop);
  how.ends_when_idle_for = 1200_ms; // which is before one of 400 at this rate
  served seen;
  load::tally rare = run(what, how, seen, 5);
  rare.settle();
  CHECK(rare.idle_lost > 1);
  CHECK_EQ(rare.lost, 0u);
  CHECK_EQ(rare.went_wrong(), 0u);
  CHECK_EQ(rare.right + rare.idle_lost, rare.asked);
  CHECK_EQ(of_call(rare, "POST /orders").not_right, rare.idle_lost);
  CHECK_EQ(shop.orders_twice, 0u);

  // As many as cannot have crossed are the server's.
  shopkeeper other; // whose orders have the same numbers again, so it is another run of the tool
  mix anew("buy");
  anew.part.connections = 1;
  anew.part.measured = 400_s;
  how = http1_shop(other);
  how.ends_when_idle_for = 300_ms;
  load::tally often = run(anew, how, seen, 5);
  often.settle();
  CHECK(often.lost > 100);
  CHECK_EQ(often.idle_lost, 0u);
  CHECK_EQ(often.right + often.lost, often.asked);
  CHECK_EQ(other.orders_twice, 0u);
}

TEST_CASE("load: what a run drew and what was right are counted from its first moment on") {
  shopkeeper shop;
  served seen;
  const load::tally told = run(mix("browse"), http1_shop(shop), seen);
  std::uint64_t drawn = 0, right = 0;
  for (const load::call_tally& each : told.calls) {
    drawn += each.drawn;
    right += each.right_in_all;
  }
  CHECK(right > told.right); // it settles for 100 ms
  CHECK_EQ(right, shop.requests);
  CHECK(drawn >= right);
  CHECK(drawn <= right + 8); // one that waits for each connection, and one under way
  CHECK(of_call(told, "POST /orders").right_in_all <= shop.of["POST /orders"]);
  CHECK(of_call(told, "POST /orders").drawn >= shop.of["POST /orders"]);
  load::tally sum; // of two threads
  sum.add(told);
  sum.add(told);
  const load::call_tally& orders = of_call(told, "POST /orders");
  CHECK_EQ(of_call(sum, "POST /orders").drawn, 2 * orders.drawn);
  CHECK_EQ(of_call(sum, "POST /orders").right_in_all, 2 * orders.right_in_all);
  // Whose orders they were, and the sessions that are used once.
  CHECK_EQ(orders.customers_right, shop.buyers);
  CHECK(orders.customers_drawn >= shop.buyers);
  CHECK(orders.customers_drawn <= shop.buyers + 10'000 * (orders.drawn - orders.right_in_all));
  CHECK_EQ(of_call(sum, "POST /orders").customers_right, 2 * orders.customers_right);
  CHECK_EQ(of_call(sum, "POST /orders").customers_drawn, 2 * orders.customers_drawn);
  CHECK(shop.cold > 20);
  CHECK_EQ(told.cold_right, shop.cold);
  CHECK(told.cold_sent >= shop.cold);
  CHECK(told.cold_sent <= shop.cold + 4);
  CHECK_EQ(sum.cold_sent, 2 * told.cold_sent);
  CHECK_EQ(sum.cold_right, 2 * told.cold_right);
  CHECK_EQ(told.left_open(), drawn - right);
  CHECK_EQ(sum.left_open(), 2 * told.left_open());
}

TEST_CASE("load: an order on a connection that the server ends with an error is lost") {
  mix what("buy");
  what.part.connections = 1;
  what.part.measured = 100_s;
  shopkeeper shop;
  http2_behaviour how = http2_shop(shop);
  how.goes_after = 2; // the first is answered: without that the server answers nothing
  how.goes_with = http2::error_code::internal_error;
  http2_served seen;
  // Most come after a pause, so by the time alone they could have crossed with the end of an idle
  // connection. Before settle(), which tells that so many cannot have done so.
  const load::tally told = run(what, how, seen, 5);
  CHECK(told.right > 100);
  CHECK(told.idle_sent > 100);
  CHECK(told.lost > 100);
  CHECK_EQ(told.idle_lost, 0u);
  CHECK(told.left_open() >= told.lost); // the server may have done them, and later than the run
}

TEST_CASE("load: an answer to half a body leaves the others on the connection alone") {
  shopkeeper shop;
  http2_behaviour how = http2_shop(shop);
  how.window = 40;
  how.stops_at_window = true;
  http2_served seen;
  const load::tally told = run(mix("browse", 5), how, seen);
  const load::call_tally& orders = of_call(told, "POST /orders");
  CHECK(orders.not_right > 20);
  CHECK_EQ(orders.done_in_time, 0u);
  CHECK_EQ(told.right + orders.not_right, told.asked);
  CHECK(told.right > 1000);
  CHECK_EQ(told.unanswered, 0u);
  CHECK_EQ(seen.connections, 4u);
}

TEST_CASE("load: a request that acts goes out again only when the server had not begun with it") {
  shopkeeper shop;
  std::uint64_t number = 0;
  http2_behaviour how;
  how.reply = [&](const asked_for& what) {
    if (++number % 10 == 0)
      return stream_answer{.reset = true, .refuses = true};
    return shop.by_stream(what);
  };
  http2_served seen;
  const load::tally told = run(mix("buy", 5), how, seen);
  CHECK(told.refused > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(shop.orders_twice, 0u);

  // A connection that ends without a word may have brought it.
  shopkeeper other;
  how = http2_shop(other);
  how.drops_at = 10;
  const load::tally dropped = run(mix("buy", 5), how, seen);
  CHECK(dropped.lost > 100);
  CHECK_EQ(dropped.right + dropped.lost, dropped.asked);
  CHECK_EQ(other.orders_twice, 0u);

  // One that ends with an error, and says from which request on it has done nothing.
  shopkeeper failing;
  how = http2_shop(failing);
  how.goes_after = 8; // five go out together, so that two are behind it
  how.goes_with = vtr::http2::error_code::internal_error;
  const load::tally ended = run(mix("buy", 5), how, seen);
  CHECK(ended.lost > 100);
  CHECK(ended.thrown_back > 100);
  CHECK_EQ(ended.right + ended.lost, ended.asked);
  CHECK_EQ(failing.orders_twice, 0u);
}

TEST_CASE("load: the shop's mix by HTTP/3 gets the right answer to every call") {
  shopkeeper shop;
  http3_behaviour how;
  how.reply = [&shop](const asked_for& what) {
    http3_reply out;
    static_cast<stream_answer&>(out) = shop.by_stream(what);
    return out;
  };
  http3_served seen;
  mix what("browse", 10);
  load::part mine = load::testing::http3_part();
  mine.right = &what.right;
  mine.at_once = 10;
  mine.measured = 500_ms;
  const load::tally told = load::testing::run_http3(mine, how, seen);
  all_right(told, shop);
  CHECK(shop.of["POST /orders"] > 100);
  CHECK_EQ(seen.most_open, 10u);
}

TEST_CASE("load: an order whose connection of HTTP/3 ends is lost, and not sent again") {
  shopkeeper shop;
  http3_behaviour how;
  how.reply = [&shop](const asked_for& what) {
    http3_reply out;
    static_cast<stream_answer&>(out) = shop.by_stream(what);
    return out;
  };
  how.drops_at = 10;
  http3_served seen;
  mix what("buy", 5);
  load::part mine = load::testing::http3_part();
  mine.right = &what.right;
  mine.at_once = 5;
  mine.measured = 1_s;
  const load::tally told = load::testing::run_http3(mine, how, seen);
  CHECK(told.lost > 100);
  CHECK_EQ(told.right + told.lost, told.asked);
  CHECK_EQ(shop.orders_twice, 0u);
}

TEST_CASE("load: a wrong answer to one call counts for that call") {
  shopkeeper shop;
  behaviour how;
  how.reply = [&](const asked_for& what) {
    std::string out = shop.by_http1(what);
    if (what.path == "/me") // a customer of another id, as long as before
      out[out.find("\"id\":") + 5] ^= 1;
    if (what.path == "/orders" && what.method == "GET")
      return std::string("HTTP/1.1 500 X\r\nContent-Length: 0\r\n\r\n");
    return out;
  };
  served seen;
  const load::tally told = run(mix("browse"), how, seen);
  CHECK(told.wrong_content > 100);
  CHECK_EQ(told.wrong_content, of_call(told, "GET /me").not_right);
  CHECK(told.wrong_status > 100);
  CHECK_EQ(told.wrong_status, of_call(told, "GET /orders").not_right);
  CHECK_EQ(told.other_status, 500);
  CHECK_EQ(told.right + told.wrong_content + told.wrong_status, told.asked);
  CHECK_EQ(of_call(told, "GET /me").done_in_time, 0u);
}

TEST_CASE("load: a call without an answer at the end is in its line too") {
  shopkeeper shop;
  behaviour how = http1_shop(shop);
  how.stands_still = time::instant{} + 1_s;
  how.stands_still_for = 100_s;
  served seen;
  const load::tally told = run(mix("me"), how, seen);
  CHECK_EQ(told.unanswered, 4u);
  const load::call_tally& its = of_call(told, "GET /me");
  CHECK_EQ(its.not_right, 4u);
  CHECK(its.latency.most().at_least);
}

namespace {

using looked = std::expected<load::found, std::string>;

task<looked> look_beside(network& net, const load::options& what, const behaviour& how,
                         served& seen, load::belief& whom, load::scenario* mix,
                         exec::open_scope& scope) {
  scope.start(load::testing::serve_all(net, port, how, seen, scope));
  looked told = co_await load::look(net, what, whom, mix);
  scope.cancel();
  co_return told;
}
task<looked> look_beside(network& net, const load::options& what, const http2_behaviour& how,
                         http2_served& seen, load::belief& whom, load::scenario* mix,
                         exec::open_scope& scope) {
  scope.start(load::testing::serve_http2(net, port, how, seen, scope));
  looked told = co_await load::look(net, what, whom, mix);
  scope.cancel();
  co_return told;
}
template <class How, class Seen>
task<looked> look_and_stop(network& net, const load::options& what, const How& how, Seen& seen,
                           load::belief& whom, load::scenario* mix) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_beside(net, what, how, seen, whom, mix, scope); });
}
template <class How, class Seen>
looked look(std::vector<const char*> typed, const How& how, Seen& seen) {
  const auto what = load::read_options(typed);
  REQUIRE(what);
  const auto all = load::make_scenario(what->mix);
  REQUIRE(all != nullptr);
  network net;
  load::belief whom;
  looked out = net::run(
      net, [&](network& on) { return look_and_stop(on, *what, how, seen, whom, all.get()); });
  if (out)
    CHECK(out->right.of == all.get());
  return out;
}

} // namespace

TEST_CASE("load: the first look asks for each call of a scenario once") {
  shopkeeper shop;
  served seen;
  CHECK(look({"localhost:8080", "--scenario", "browse"}, http1_shop(shop), seen).has_value());
  CHECK_EQ(shop.requests, 6u);
  shopkeeper other;
  http2_served streams;
  CHECK(look({"localhost:8080", "--scenario=browse", "--http2"}, http2_shop(other), streams)
            .has_value());
  CHECK_EQ(other.requests, 6u);
  CHECK_EQ(streams.bodies, 1u);
}

TEST_CASE("load: a first answer that is not the scenario's is told with what came") {
  served seen;
  behaviour how; // "hello", whatever is asked
  const looked other = look({"localhost:8080", "--scenario", "browse"}, how, seen);
  REQUIRE(!other);
  CHECK(has(other.error(), "localhost:8080 answers GET /"));
  CHECK(has(other.error(), "with another content than it has to have: hello\n"));
  CHECK(has(other.error(), "benchmarks/suite/contract.md"));

  how.answer = [](std::uint64_t) {
    return std::string("HTTP/1.1 404 X\r\nContent-Length: 300\r\n\r\n\x1b[2J") +
           std::string(296, 'n');
  };
  const looked none = look({"localhost:8080", "--scenario", "json"}, how, seen);
  REQUIRE(!none);
  CHECK(has(none.error(), "with status 404, not 200:  [2Jnnn")); // no escape for the terminal
  CHECK(has(none.error(), "nnn ...\n"));
}
