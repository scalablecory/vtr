// http3::server with an object for each request (`for_one`, server.hpp's header comment): every
// call about a request goes to its own, it goes when the response is with QUIC, no block of memory
// that is refused loses one, the end's two signals, and the refusals in the handler's words. Over
// the simulator's datagram network, against the HTTP/3 test client.
#include "http3_server_scenario.hpp"

#include <cstdint>
#include <exception>
#include <memory>
#include <stdexcept>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>

using namespace http3_server_scenario;

namespace {

// More than QUIC holds of a stream whose client takes nothing, and less than the scenario's
// response buffers.
const std::string big(20000, 'b');

// The server's handler: it makes the objects, and counts them.
struct ferry {
  class for_one;
  exec::executor* ex = nullptr;
  int made = 0, alive = 0, most_alive = 0;
  bool refuses = false;           // the next object's constructor throws
  int mistaken = 0;               // calls that came to the object of another request
  std::vector<std::string> ended; // the paths of the handlers that have returned
  std::vector<std::string> gone;  // the paths of the objects, as they went
  io::ipv6_endpoint from;         // of the last request
};

// One request. It learns its path when it is asked `streams`, and each later call is compared with
// that. /s/ is streamed; /wait-N takes N ms or until its stop; /deaf takes 200 ms and hears none;
// /s/news goes on until its stop; /big answers `big`; /throw and /s/throw fail. The others
// answer at once. POST reads its body first. An answer is the path.
class ferry::for_one {
public:
  for_one(ferry& of, const auto& connection) : of_(&of) {
    if (of.refuses)
      throw std::runtime_error("no object");
    of.from = connection.peer_endpoint();
    ++of.made;
    ++of.alive;
    of.most_alive = std::max(of.most_alive, of.alive);
  }
  for_one(const for_one&) = delete;
  for_one& operator=(const for_one&) = delete;
  ~for_one() {
    --of_->alive;
    of_->gone.push_back(path_);
  }

  static constexpr bool pulls_body = true;
  bool streams(const http::request_head& head) const noexcept {
    path_ = std::string(head.target);
    return head.target.starts_with("/s/");
  }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    is_mine(rq.head);
    const returns mark{this};
    if (path_ == "/throw")
      throw std::runtime_error("failed");
    if (path_.starts_with("/wait-"))
      co_await io::pause_until(
          *of_->ex, of_->ex->now() + time::milliseconds(std::stoi(path_.substr(6))), rq.stop());
    if (path_ == "/deaf")
      co_await io::pause_until(*of_->ex, of_->ex->now() + time::milliseconds(200),
                               io::cancel_token{});
    if (http::body_stream* const body = rq.streamed_body()) {
      while (true) {
        const auto piece = co_await body->read();
        if (!piece || piece->empty())
          break;
      }
    }
    (void)rs.write(path_ == "/big" ? big : path_);
  }
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    is_mine(head);
    const returns mark{this};
    if (path_ == "/s/throw")
      throw std::runtime_error("failed");
    (void)co_await out.write(std::string_view(path_));
    if (path_ == "/s/news")
      co_await io::pause_until(*of_->ex, of_->ex->now() + time::seconds(3600), out.stop());
  }
  void on_failure(const http::request_head& head, const std::exception*) noexcept {
    is_mine(head);
    failed_ = true;
  }
  void failure_response(const http::request_head& head, const std::exception*,
                        http::response& rs) noexcept {
    is_mine(head);
    rs.status = failed_ ? 503 : 500;
    (void)rs.write(path_);
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept {
    of_->mistaken += head == nullptr || head->target != path_;
    if (path_ == "/large-as-success")
      rs.status = 200;
    (void)rs.write(path_ + ": ");
    (void)rs.write(why);
  }

private:
  // At the end of a handler's frame it is still there.
  struct returns {
    for_one* of;
    ~returns() { of->of_->ended.push_back(of->path_); }
  };
  void is_mine(const http::request_head& head) noexcept { of_->mistaken += head.target != path_; }

  ferry* of_;
  mutable std::string path_;
  bool failed_ = false;
};

// One server, and one client whose connection stays open.
template <class Frames = alloc::default_pool>
struct crossing {
  explicit crossing(h3::server_config cfg = {}, turn_log* watch = nullptr)
      : sc(seen, {.latency = time::milliseconds(5)}, 1, cfg, watch) {
    seen.ex = &sc.fx.ex;
    sc.app.close_when_done = false;
  }
  void starts() { sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched)); }
  // One more request, once the client runs.
  h3::testing::exchange& ask(std::string path, std::string body = {}) {
    sc.app.requests.push_back(get(std::move(path)));
    h3::testing::exchange& one = sc.app.requests.back();
    one.body = std::move(body);
    if (!one.body.empty())
      one.method = "POST";
    if (sc.srv->conn[0].state() == quic::conn_state::established)
      poke(sc);
    return one;
  }
  bool gets(const h3::testing::exchange& one) {
    return sc.fx.run_until([&] { return one.done; });
  }
  bool all_gone() {
    return sc.fx.run_until([&] { return seen.alive == 0; });
  }
  void passes(time::duration span) {
    (void)sc.fx.run_until([] { return false; }, span);
  }

  ferry seen;
  scenario<ferry, Frames> sc;
};

// A heap whose takes from the `at`-th on are refused, `count` of them.
struct refusing_heap {
  std::size_t out = 0, takes = 0, at = ~std::size_t{0}, count = 0, refused = 0;
};
void* refusing_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& heap = *static_cast<refusing_heap*>(ctx);
  const std::size_t n = heap.takes++;
  if (n >= heap.at && n - heap.at < heap.count) {
    ++heap.refused;
    return nullptr;
  }
  heap.out += bytes;
  return alloc::default_take(nullptr, bytes, align);
}
void refusing_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<refusing_heap*>(ctx)->out -= bytes;
  alloc::default_give(nullptr, block, bytes, align);
}

// The buffered kind, whose call returns nothing to await.
struct counter {
  struct for_one {
    explicit for_one(counter& all) noexcept : of(&all), number(++all.made) { ++of->alive; }
    ~for_one() { --of->alive; }
    void operator()(const http::request& rq, http::response& rs) const {
      if (number == 2)
        throw std::runtime_error("failed");
      (void)rs.write(rq.path() == "/big" ? big : std::to_string(number));
    }
    void on_failure(const http::request_head&, const std::exception*) const noexcept {
      of->failed = number;
    }
    counter* of;
    int number;
  };
  int made = 0, alive = 0, failed = 0;
};

// One that streams /s/ and is given the others' bodies whole. Each second object's constructor
// throws when `fails`.
struct whole_bodies {
  struct for_one {
    explicit for_one(whole_bodies& all) : of(&all) {
      if (++of->made % 2 == 0 && of->fails)
        throw std::runtime_error("no object");
      ++of->alive;
    }
    for_one(const for_one&) = delete;
    for_one& operator=(const for_one&) = delete;
    ~for_one() { --of->alive; }
    bool streams(const http::request_head& head) const noexcept {
      return head.target.starts_with("/s/");
    }
    vtr::task<void> operator()(const http::request& rq, http::response& rs) {
      (void)rs.write(
          std::string_view(reinterpret_cast<const char*>(rq.body.data()), rq.body.size()));
      co_return;
    }
    vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
      (void)co_await out.write(head.target);
    }
    whole_bodies* of;
  };
  int made = 0, alive = 0;
  bool fails = false;
};

} // namespace

TEST_CASE("http3 for one: each block of memory refused in turn costs its own request alone, and "
          "no object stays") {
  for (const std::string_view path : {"/a", "/s/a", "/big", "/throw", "/s/throw"}) {
    for (const std::size_t count : {std::size_t{1}, std::size_t{2}, std::size_t{8}}) {
      std::size_t rounds = 0;
      for (std::size_t n = 0;; ++n) {
        REQUIRE(n < 200u);
        refusing_heap heap;
        crossing<> at;
        at.sc.fx.memory.take = refusing_take;
        at.sc.fx.memory.give = refusing_give;
        at.sc.fx.memory.ctx = &heap;
        at.sc.fx.memory.keep_spare = false;
        const auto& first = at.ask("/first");
        const auto& other = at.ask("/wait-100");
        at.starts();
        REQUIRE(at.gets(first));
        heap.at = heap.takes + n;
        heap.count = count;
        const auto& one = at.ask(std::string(path), path == "/a" ? "with a body" : "");
        REQUIRE(at.gets(one));
        const std::size_t refused = heap.refused;
        heap.count = 0;
        REQUIRE(at.gets(other));
        CHECK_EQ(other.status, 200u);
        const auto& later = at.ask("/later");
        REQUIRE(at.gets(later));
        CHECK_EQ(later.status, 200u);
        CHECK_EQ(later.response_body, "/later");
        CHECK(one.reset || one.status == 503 || (one.status == 200) != path.ends_with("throw"));
        REQUIRE(at.all_gone());
        CHECK_EQ(at.seen.mistaken, 0);
        CHECK_EQ(at.seen.made, static_cast<int>(at.seen.gone.size()));
        if (refused == 0)
          break;
        ++rounds;
      }
      CHECK(rounds >= 3u);
    }
  }
}

TEST_CASE("http3 for one: requests that are open at once have an object each, and every call "
          "about one comes to its own") {
  crossing<> at;
  std::vector<std::string> paths;
  for (const std::string_view path :
       {"/wait-100", "/body", "/s/1", "/wait-90", "/a", "/s/2", "/throw", "/s/throw"})
    paths.emplace_back(path);
  for (const std::string& path : paths)
    (void)at.ask(path, path == "/body" ? "a body" : "");
  at.starts();
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.app.all_done(); }));
  for (std::size_t i = 0; i < paths.size(); ++i) {
    CHECK_EQ(at.sc.app.requests[i].response_body, paths[i]);
    // on_failure came to the same object before
    CHECK_EQ(at.sc.app.requests[i].status, paths[i].ends_with("throw") ? 503u : 200u);
  }
  REQUIRE(at.all_gone());
  CHECK_EQ(at.seen.mistaken, 0);
  CHECK_EQ(at.seen.made, 8);
  CHECK(at.seen.most_alive >= 2);
  CHECK(at.seen.from.address().is_v4_mapped());
  CHECK_EQ(at.seen.from.address().v4(), at.sc.fx.client_ep.address());
}

TEST_CASE("http3 for one: a request whose object cannot be made is answered 500, more often than "
          "there are streams, and the others go on") {
  heap_meter heap;
  crossing<> at;
  at.sc.fx.memory.take = meter_take;
  at.sc.fx.memory.give = meter_give;
  at.sc.fx.memory.ctx = &heap;
  at.sc.fx.memory.keep_spare = false;
  const auto& other = at.ask("/wait-1000");
  at.starts();
  REQUIRE(at.sc.fx.run_until([&] { return at.seen.alive == 1; }));
  at.seen.refuses = true;
  for (int i = 0; i < 12; ++i) {
    const auto& one = at.ask(i % 2 == 0 ? "/a" : "/s/a");
    REQUIRE(at.gets(one));
    CHECK_EQ(one.status, 500u);
  }
  CHECK_EQ(at.sc.stats.handler_failures, 12u);
  at.seen.refuses = false;
  REQUIRE(at.gets(other));
  CHECK_EQ(other.status, 200u);
  CHECK_EQ(at.seen.made, 1);
  at.sc.srv->conn[0].reset();
  CHECK_EQ(at.sc.server.sessions(), 0u);
  CHECK_EQ(heap.out, 0u); // the places of the requests too
}

TEST_CASE("http3 for one: an object stays until QUIC has taken its response's last octet") {
  crossing<> at;
  at.sc.app.read_budget = 0;
  (void)at.ask("/big");
  at.starts();
  REQUIRE(at.sc.fx.run_until([&] { return at.seen.ended.size() == 1; }));
  at.passes(time::seconds(1));
  CHECK_EQ(at.seen.alive, 1);
  CHECK_EQ(at.sc.server.running(), 0u);
  at.sc.app.read_budget = ~std::size_t{0};
  poke(at.sc);
  REQUIRE(at.gets(at.sc.app.requests[0]));
  CHECK(at.sc.app.requests[0].response_body == big);
  CHECK(at.all_gone());
}

TEST_CASE("http3 for one: the object of a connection that ends goes, but not before its handler "
          "has returned") {
  for (const bool made_anew : {false, true}) { // for another client, without a turn of its own
    crossing<> at;
    at.sc.app.read_budget = 0;
    (void)at.ask("/big");
    (void)at.ask("/deaf");
    at.starts();
    REQUIRE(at.sc.fx.run_until([&] { return at.seen.alive == 2 && at.seen.ended.size() == 1; }));
    if (made_anew) {
      at.sc.srv->conn[0].reset();
    } else {
      at.sc.srv->conn[0].close(0);
      poke(at.sc);
      at.passes(time::milliseconds(20));
    }
    REQUIRE(at.seen.gone.size() == 1u);
    CHECK_EQ(at.seen.gone[0], "/big");
    REQUIRE(at.all_gone());
    CHECK_EQ(at.seen.ended.size(), 2u);
    CHECK_EQ(at.sc.server.sessions(), 0u);
  }
}

TEST_CASE("http3 for one: the end stops what streams at once, and the others at the cut, whose "
          "answers are sent; a watch hears of each turn meanwhile") {
  for (const bool watched : {false, true}) { // a serve() of its own each
    h3::server_config cfg;
    cfg.drain_timeout = time::seconds(6);
    turn_log watch;
    crossing<> at(cfg, watched ? &watch : nullptr);
    const auto& news = at.ask("/s/news");
    const auto& soon = at.ask("/wait-1000");
    const auto& late = at.ask("/wait-60000");
    at.starts();
    REQUIRE(at.sc.fx.run_until([&] { return at.seen.alive == 3; }));
    at.passes(time::milliseconds(50));
    const time::instant ending = at.sc.fx.ex.now();
    at.sc.stop_server();
    REQUIRE(at.gets(news));
    CHECK(at.sc.fx.ex.now() - ending < time::milliseconds(100));
    CHECK_EQ(news.response_body, "/s/news");
    CHECK(!news.reset);
    REQUIRE(at.gets(soon));
    CHECK_EQ(soon.response_body, "/wait-1000");
    CHECK(at.sc.fx.ex.now() - ending > time::milliseconds(900));
    at.passes(time::seconds(2));
    CHECK(!late.done);
    at.sc.cut.request_cancel();
    REQUIRE(at.gets(late));
    CHECK_EQ(late.status, 200u);
    CHECK_EQ(late.response_body, "/wait-60000");
    REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }));
    CHECK(at.sc.fx.ex.now() - ending < time::seconds(5)); // its client had acknowledged everything
    CHECK_EQ(at.sc.stats.drain_closes, 0u);
    CHECK_EQ(at.seen.alive, 0);
    CHECK_EQ(watch.handshaking >= 1, watched);
    CHECK_EQ(watch.confirmed >= 3, watched); // the answers
  }
}

TEST_CASE("http3 for one: at the end of the drain a handler that hears its stop is stopped "
          "without a cut") {
  h3::server_config cfg;
  cfg.drain_timeout = time::seconds(1);
  crossing<> at(cfg);
  (void)at.ask("/wait-60000");
  at.starts();
  REQUIRE(at.sc.fx.run_until([&] { return at.seen.alive == 1; }));
  const time::instant ending = at.sc.fx.ex.now();
  at.sc.stop_server();
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }));
  CHECK(at.sc.fx.ex.now() - ending < time::seconds(3));
  CHECK_EQ(at.seen.alive, 0);
}

TEST_CASE("http3 for one: the handler writes the body of what the server refuses itself") {
  h3::server_config cfg;
  cfg.protocol.max_body = 100;
  cfg.protocol.max_field_section_size = 1000;
  cfg.read_timeout = time::seconds(1);
  crossing<testing::counting_frames> at(cfg);
  const auto& large = at.ask("/large", std::string(5000, 'x'));
  const auto& long_one = at.ask("/" + std::string(2000, 'y'));
  auto& slow = at.ask("/slow", "half");
  slow.open_ended = true;
  at.starts();
  REQUIRE(at.gets(large));
  CHECK_EQ(large.status, 413u);
  CHECK_EQ(large.response_body, "/large: content too large");
  const auto& no_success = at.ask("/large-as-success", std::string(5000, 'x'));
  REQUIRE(at.gets(no_success));
  CHECK_EQ(no_success.status, 413u); // whatever status the handler's words set
  REQUIRE(at.gets(long_one));        // it has no object
  CHECK_EQ(long_one.status, 431u);
  CHECK_EQ(long_one.response_body, "");
  REQUIRE(at.gets(slow));
  CHECK_EQ(slow.status, 408u);
  CHECK_EQ(slow.response_body, "/slow: request body timeout");
  at.sc.frames.refusals = 1;
  const auto& no_frame = at.ask("/a");
  REQUIRE(at.gets(no_frame));
  CHECK_EQ(no_frame.status, 503u);
  CHECK_EQ(no_frame.response_body, "/a: no memory for the request");
  const auto& fine = at.ask("/fine");
  REQUIRE(at.gets(fine));
  CHECK_EQ(fine.status, 200u);
  REQUIRE(at.all_gone());
  CHECK_EQ(at.seen.mistaken, 0);
  CHECK_EQ(at.seen.made, 5);
}

TEST_CASE("http3 for one: a handler that streams some requests has the others' bodies whole") {
  for (const bool fails : {false, true}) {
    whole_bodies h{.fails = fails};
    scenario<whole_bodies> sc(h);
    sc.app.requests.push_back(get("/a"));
    sc.app.requests.back().method = "POST";
    sc.app.requests.back().body = std::string(20000, 'x') + "end";
    sc.app.requests.push_back(get("/s/b"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.all_done(); }));
    // Four are made: one for /a's head, two for /s/b, of which the first is the one that throws,
    // and one for /a, whole.
    CHECK_EQ(h.made, 4);
    CHECK_EQ(sc.app.requests[0].status, fails ? 500u : 200u);
    CHECK_EQ(sc.app.requests[1].status, 200u);
    CHECK_EQ(sc.app.requests[1].response_body, "/s/b");
    if (!fails)
      CHECK(sc.app.requests[0].response_body == sc.app.requests[0].body);
    CHECK_EQ(sc.stats.requests, 2u);
    CHECK(sc.fx.run_until([&] { return h.alive == 0; }));
  }
}

TEST_CASE("http3 for one: a buffered handler has an object for each request too") {
  counter h;
  scenario<counter> sc(h);
  sc.app.close_when_done = false;
  sc.app.read_budget = 0;
  for (const std::string_view path : {"/big", "/b", "/c"})
    sc.app.requests.push_back(get(std::string(path)));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return h.made == 3; }));
  (void)sc.fx.run_until([] { return false; }, time::seconds(1));
  CHECK_EQ(h.alive, 1);
  sc.app.read_budget = ~std::size_t{0};
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return sc.app.all_done(); }));
  CHECK(sc.app.requests[0].response_body == big);
  CHECK_EQ(sc.app.requests[1].status, 500u);
  CHECK_EQ(h.failed, 2);
  CHECK_EQ(sc.app.requests[2].response_body, "3");
  CHECK(sc.fx.run_until([&] { return h.alive == 0; }));
}
