// Filters (filters.hpp) behind the servers of HTTP/1.1, HTTP/2 and HTTP/3 over simulated
// networks with a virtual clock. Many visitors ask at once, on one connection where the
// protocol has streams, each with a credential of its own; two filters and the handler wait
// for different times, so what they found for one is held while the others' run. Each answer
// says whom the path named, whom the first filter found and what the second added: a finding
// that reached another request shows as numbers that differ. Then what may come before a
// filter over HTTP/1.1: other forms of a target, OPTIONS, a predicate, a body. And a page
// (page.hpp) behind each of the three.
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/router.hpp>

#include "text_body.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
namespace http2 = vtr::http2;
namespace http3 = vtr::http3;
namespace quic = vtr::quic;
using namespace vtr::time;
using std::string_view_literals::operator""sv;

namespace {

using stream_t = vtr::sim::legacy::stream;
using socket_t = vtr::sim::legacy::datagram_socket;
using ex_t = vtr::exec::executor;
using arenas_t = vtr::alloc::testing::test_memory; // every block one of its own, counted

struct app {
  ex_t* ex = nullptr;
  unsigned asked = 0, served = 0; // runs of the first filter, and of handlers
  unsigned waiting = 0, most = 0; // filters that wait now, and the most at once
};

std::string_view kept(web::arena& arena, const std::string& text) {
  char* at = static_cast<char*>(arena.allocate(text.size(), 1));
  VTR_ASSERT(at != nullptr);
  std::memcpy(at, text.data(), text.size());
  return {at, text.size()};
}

// The number at the end of "Bearer 12"; 0 for anything else.
unsigned number_in(std::string_view credential) {
  unsigned number = 0;
  if (credential.starts_with("Bearer "))
    (void)std::from_chars(credential.data() + 7, credential.data() + credential.size(), number);
  return number;
}

struct visitor {
  unsigned id = 0;
  std::string_view name; // in the request's arena
};
struct rights {
  unsigned id = 0;
};

// A number that 5 divides has no visitor, which is known only after the wait.
web::handler_task<web::result<visitor, web::unauthorized_t<"Bearer">>>
who(app& a, web::field<"authorization"> given, web::arena& arena) {
  ++a.asked;
  const unsigned id = number_in(given.value);
  a.most = std::max(a.most, ++a.waiting);
  (void)co_await a.ex->sleep_for(milliseconds(1 + id * 37 % 50));
  --a.waiting;
  if (id % 5 == 0)
    co_return web::unauthorized<"Bearer">();
  co_return visitor{id, kept(arena, "v" + std::to_string(id))};
}
web::handler_task<web::result<rights, web::forbidden_t>> may(app& a, const visitor& v,
                                                             web::arena& arena) {
  (void)arena;
  (void)co_await a.ex->sleep_for(milliseconds(1 + v.id * 23 % 40));
  co_return rights{v.id * 100};
}
web::handler_task<std::string_view> bill(app& a, unsigned path, const visitor& v, const rights& r,
                                         web::arena& arena) {
  (void)co_await a.ex->sleep_for(milliseconds(1 + v.id * 13 % 30));
  ++a.served;
  co_return kept(arena, std::to_string(path) + ' ' + std::to_string(v.id) + ' ' +
                            std::string(v.name) + ' ' + std::to_string(r.id) + '\n');
}
std::string_view note(app& a, const visitor& v, web_testing::text_body text) {
  (void)v;
  (void)text;
  ++a.served;
  return "noted\n";
}
std::string_view secret(app& a) {
  ++a.served;
  return "secret\n";
}
std::string_view open_page() { return "open\n"; }

struct shown {
  std::string_view name;
};
web::page missing(http::response& answer) {
  web::page out(answer);
  answer.status = 404;
  out.add<"<p>nobody</p>">();
  return out;
}
// Behind each protocol's server, whose responses begin differently.
web::page page_of(std::string_view name, http::response& answer) {
  web::page out(answer);
  out.add<"<h1>{name}</h1>">(shown{name});
  if (name == "none")
    return missing(answer);
  for (int i = 0; i < 100; ++i)
    out.add<"<p title=\"{name}\">&amp;</p>">(shown{name});
  return out;
}
std::string whole_page() {
  std::string all = "<h1>a&lt;b</h1>";
  for (int i = 0; i < 100; ++i)
    all += "<p title=\"a&lt;b\">&amp;</p>";
  return all;
}

struct api
    : web::routes<web::get<"/open", open_page>, web::get<"/page/{name}", page_of>,
                  web::group<"/me", web::filter<who>, web::get<"/secret", secret>,
                             web::get<"/typed", secret, web::accepts<"text/plain">>,
                             web::post<"/notes", note>,
                             web::group<"/bills", web::filter<may>, web::get<"/{id}", bill>>>> {};
using router_t = web::router<api, app>;

std::string expected(unsigned id) {
  const std::string n = std::to_string(id);
  return n + ' ' + n + " v" + n + ' ' + n + "00\n";
}

struct fixture {
  fixture()
      : backend(world), net(backend, {.latency = milliseconds(5)}), clock(world),
        ex(clock_ref(clock)), arenas(std::make_unique<arenas_t>()), entropy(1), router(state) {
    state.ex = &ex;
  }
  ~fixture() { end(); }
  void end() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  template <class Done>
  bool run_until(Done&& done, duration limit = seconds(60)) {
    const instant end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const instant next = std::min(ex.next_timer(), world.next_event());
      if (next == instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
  bool run(vtr::task<void> t) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    vtr::start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, seconds(600));
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::datagram_network net;
  vtr::sim::virtual_clock clock;
  ex_t ex;
  vtr::fixed_buffer_pool<32768, 40> conn_pool;
  vtr::fixed_buffer_pool<16384, 40> resp_pool;
  vtr::fixed_buffer_pool<32768, 40> client_pool;
  std::unique_ptr<arenas_t> arenas;
  vtr::random::seeded_source entropy;
  vtr::io::cancel_source stop;
  app state;
  router_t router;
};

// Ends a fixture's tasks before what they use goes: declared after that.
struct ends_first {
  fixture& of;
  ~ends_first() { of.end(); }
};

// Sends `text` over HTTP/1.1 and reads what comes until nothing more does for a second.
vtr::task<void> talk(fixture& f, http::server_config& cfg, http::server_stats& stats,
                     std::string text, std::string& reply, unsigned& ended) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.router,
                                    cfg, stats, f.stop.token(), vtr::default_frames, *f.arenas));
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(client, std::move(buffer));
  for (;;) {
    vtr::io::cancel_source quiet;
    ex_t::deadline limit(f.ex, quiet, f.ex.now() + seconds(1));
    auto c = co_await client.read(f.client_pool.try_acquire(), quiet.token());
    if (!c.status || *c.status == 0)
      break;
    reply.append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
  client.abort();
  ++ended;
}

// One HTTP/1.1 connection's whole reply to `text`.
std::string said(fixture& f, std::string text) {
  http::server_config cfg;
  http::server_stats stats;
  std::string reply;
  unsigned ended = 0;
  VTR_ASSERT(f.run(talk(f, cfg, stats, std::move(text), reply, ended)));
  VTR_ASSERT(f.run_until([&] { return f.ex.stats().live_tasks == 0; }));
  return reply;
}

unsigned count_of(std::string_view text, std::string_view part) {
  unsigned n = 0;
  for (std::size_t at = text.find(part); at != text.npos; at = text.find(part, at + 1))
    ++n;
  return n;
}

constexpr unsigned visitors = 24; // of whom 5, 10, 15 and 20 are refused
constexpr unsigned refused = 4;

std::string bill_of(unsigned id) { return "/me/bills/" + std::to_string(id); }
std::string bearer(unsigned id) { return "Bearer " + std::to_string(id); }

vtr::task<void> exchange(http2::client<stream_t, ex_t>& c, std::vector<http2::client_request>& rq,
                         std::vector<http2::client_response>& rs, bool& ok) {
  ok = co_await c.exchange(rq, rs);
}
vtr::task<void> close(http2::client<stream_t, ex_t>& c) { co_await c.close(); }

// HTTP/3: a QUIC connection's memory, 32 streams at once.
using storage = quic::connection_storage<32, 8192, 4096, 64>;

struct h3_server {
  std::unique_ptr<storage> memory = std::make_unique<storage>();
  quic::connection connection{memory->memory()};
  quic::testing::fake_tls tls{{.side = quic::role::server, .seed = 9}};
  std::array<quic::connection*, 1> slots{&connection};
  static quic::tls_session* session(void* self, std::size_t) noexcept {
    return &static_cast<h3_server*>(self)->tls;
  }
};

vtr::task<void> serve(auto& server, quic::endpoint& ep, vtr::io::cancel_token stop) {
  co_await server.serve(ep, stop);
}
vtr::task<void> ask(fixture& f, socket_t& socket, vtr::fixed_buffer_pool<2048, 64>& datagrams,
                    quic::config config, quic::path_address to, http3::testing::client& client,
                    bool& done) {
  auto memory = std::make_unique<storage>();
  quic::connection connection(memory->memory());
  quic::testing::fake_tls tls({.seed = 3});
  quic::driver_stats stats;
  quic::driver<socket_t, ex_t> driver(socket, f.ex, datagrams, stats);
  if (connection.connect(config, tls, to, f.ex.now()))
    co_await driver.run(connection, client, f.stop.token());
  done = true;
}

} // namespace

TEST_CASE("web filter over http/1.1: many connections at once each get their own visitor") {
  fixture f;
  http::server_config cfg;
  http::server_stats stats;
  std::deque<std::string> replies(visitors);
  unsigned ended = 0;
  const ends_first tasks{f};
  // Each connection asks twice, for two visitors, without waiting for the first answer.
  for (unsigned i = 1; i <= visitors; ++i) {
    std::string text;
    for (const unsigned id : {i, i + visitors})
      text += "GET " + bill_of(id) + " HTTP/1.1\r\nHost: a\r\nAuthorization: " + bearer(id) +
              "\r\n\r\n";
    f.ex.spawn(talk(f, cfg, stats, text, replies[i - 1], ended));
  }
  REQUIRE(f.run_until([&] { return ended == visitors; }));
  for (unsigned i = 1; i <= visitors; ++i) {
    const std::string& reply = replies[i - 1];
    for (const unsigned id : {i, i + visitors})
      CHECK_EQ(count_of(reply, "\r\n\r\n" + expected(id)), id % 5 == 0 ? 0u : 1u);
    CHECK_EQ(count_of(reply, "HTTP/1.1 401 "),
             unsigned(i % 5 == 0) + unsigned((i + visitors) % 5 == 0));
  }
  CHECK_EQ(f.state.asked, 2 * visitors);
  CHECK_EQ(f.state.most, visitors); // all of them were behind the filter at once
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web filter over http/2: the streams of one connection each get their own visitor") {
  fixture rig;
  http2::server_config cfg;
  http2::server_stats stats;
  http2::client_config ccfg;
  http2::client_stats cstats;
  auto [near, far] = vtr::sim::legacy::make_stream_pair(rig.backend);
  rig.ex.spawn(http2::serve_connection(std::move(far), rig.ex, rig.conn_pool, rig.resp_pool,
                                       rig.router, cfg, stats, rig.stop.token(), *rig.arenas));
  http2::client<stream_t, ex_t> client(near, rig.ex, rig.client_pool, ccfg, cstats);
  const ends_first tasks{rig};
  for (unsigned round = 0; round < 3; ++round) { // the later ones on streams used before
    std::deque<vtr::alloc::arena> heads;
    std::deque<std::string> texts;
    std::deque<http::field> fields;
    std::vector<std::vector<std::byte>> bodies(visitors, std::vector<std::byte>(256));
    std::vector<http2::client_request> rq;
    std::vector<http2::client_response> rs(visitors);
    for (unsigned i = 1; i <= visitors; ++i) {
      const unsigned id = i + round * 25;
      const std::string& path = texts.emplace_back(bill_of(id));
      fields.push_back({"authorization", texts.emplace_back(bearer(id))});
      rq.push_back({.authority = "a", .path = path, .fields = {&fields.back(), 1}});
      rs[i - 1].body_storage = bodies[i - 1];
      rs[i - 1].arena = &heads.emplace_back(*rig.arenas);
    }
    bool ok = false;
    REQUIRE(rig.run(exchange(client, rq, rs, ok)));
    CHECK(ok);
    for (unsigned i = 1; i <= visitors; ++i) {
      const std::string_view body(reinterpret_cast<const char*>(bodies[i - 1].data()),
                                  rs[i - 1].body_size);
      CHECK_EQ(rs[i - 1].status, i % 5 == 0 ? 401 : 200);
      if (i % 5 != 0)
        CHECK_EQ(body, expected(i + round * 25));
    }
  }
  CHECK_EQ(rig.state.asked, 3 * visitors);
  CHECK_EQ(rig.state.served, 3 * (visitors - refused));
  CHECK_EQ(rig.state.most, 16u); // the server's streams, all behind the filter at once
  REQUIRE(rig.run(close(client)));
  REQUIRE(rig.run_until([&] { return rig.arenas->live == 0; }));
}

TEST_CASE("web filter over http/3: the streams of one connection each get their own visitor") {
  fixture rig;
  const vtr::io::ipv4_endpoint at{vtr::io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  const vtr::io::ipv4_endpoint from{vtr::io::ipv4_address::from_octets(10, 0, 0, 2), 50000};
  std::array<std::byte, 32> key{};
  quic::config config{.entropy = vtr::random::entropy_ref(rig.entropy), .static_key = key};
  config.max_streams_bidi = 16;
  config.max_streams_uni = 3;
  // A side keeps slots of its storage for the streams its peer may open: with the server's
  // numbers the client would have five left for its requests.
  quic::config asking = config;
  asking.max_streams_bidi = 1;
  vtr::fixed_buffer_pool<2048, 64> datagrams;
  h3_server side;
  quic::endpoint ep({.connection = config, .tls = {&side, &h3_server::session}}, side.slots);
  socket_t near(*socket_t::bind(rig.net, from)), far(*socket_t::bind(rig.net, at));
  http3::server_config cfg;
  http3::server_stats stats;
  quic::driver_stats dstats;
  http3::server<socket_t, ex_t, router_t> server(far, rig.ex, datagrams, rig.resp_pool, rig.router,
                                                 *rig.arenas, cfg, stats, dstats);
  http3::testing::client client;
  bool done = false;
  const ends_first tasks{rig};
  rig.ex.spawn(serve(server, ep, rig.stop.token()));
  for (unsigned i = 1; i <= 2 * visitors; ++i) { // the second half on slots used before
    http3::testing::exchange x;
    x.path = bill_of(i);
    x.fields = {{"authorization", bearer(i)}};
    client.requests.push_back(std::move(x));
  }
  for (const char* path : {"/page/a%3Cb", "/page/none"}) { // a page comes whole here too
    http3::testing::exchange x;
    x.path = path;
    client.requests.push_back(std::move(x));
  }
  rig.ex.spawn(ask(rig, near, datagrams, asking, quic::to_path(at), client, done));
  REQUIRE(rig.run_until([&] { return done; }, seconds(120)));
  for (unsigned i = 1; i <= 2 * visitors; ++i) {
    CHECK_EQ(client.requests[i - 1].status, i % 5 == 0 ? 401 : 200);
    if (i % 5 != 0)
      CHECK_EQ(client.requests[i - 1].response_body, expected(i));
  }
  const http3::testing::exchange& page = client.requests[std::size_t{2} * visitors];
  const http3::testing::exchange& none = client.requests[std::size_t{2} * visitors + 1];
  CHECK_EQ(page.status, 200);
  CHECK(page.response_body == whole_page());
  CHECK_EQ(none.status, 404);
  CHECK_EQ(none.response_body, "<p>nobody</p>");
  CHECK_EQ(rig.state.asked, 2 * visitors);
  CHECK_EQ(rig.state.most, 16u); // the connection's streams, all behind the filter at once
}

TEST_CASE("web page over http/1.1: it comes whole, and one takes another's place") {
  fixture f;
  const std::string good = said(f, "GET /page/a%3Cb HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(good.starts_with("HTTP/1.1 200 "));
  CHECK(good.ends_with("\r\n\r\n" + whole_page()));
  const std::string none = said(f, "GET /page/none HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(none.starts_with("HTTP/1.1 404 "));
  CHECK(none.ends_with("\r\n\r\n<p>nobody</p>"));
}

TEST_CASE("web page over http/2: it comes whole, and one takes another's place") {
  fixture rig;
  http2::server_config cfg;
  http2::server_stats stats;
  http2::client_config ccfg;
  http2::client_stats cstats;
  auto [near, far] = vtr::sim::legacy::make_stream_pair(rig.backend);
  rig.ex.spawn(http2::serve_connection(std::move(far), rig.ex, rig.conn_pool, rig.resp_pool,
                                       rig.router, cfg, stats, rig.stop.token(), *rig.arenas));
  http2::client<stream_t, ex_t> client(near, rig.ex, rig.client_pool, ccfg, cstats);
  const ends_first tasks{rig};
  std::vector<http2::client_request> rq{{.authority = "a", .path = "/page/a%3Cb"},
                                        {.authority = "a", .path = "/page/none"}};
  std::vector<http2::client_response> rs(rq.size());
  std::vector<std::vector<std::byte>> bodies(rq.size(), std::vector<std::byte>(8192));
  vtr::alloc::arena heads(*rig.arenas);
  for (std::size_t i = 0; i < rs.size(); ++i) {
    rs[i].body_storage = bodies[i];
    rs[i].arena = &heads;
  }
  bool ok = false;
  REQUIRE(rig.run(exchange(client, rq, rs, ok)));
  REQUIRE(ok);
  const auto body = [&](std::size_t i) {
    return std::string(reinterpret_cast<const char*>(bodies[i].data()), rs[i].body_size);
  };
  CHECK_EQ(rs[0].status, 200);
  CHECK(body(0) == whole_page());
  CHECK_EQ(rs[1].status, 404);
  CHECK_EQ(body(1), "<p>nobody</p>");
  REQUIRE(rig.run(close(client)));
}

TEST_CASE("web filter over http/1.1: no form of a target goes past the filter") {
  for (const std::string_view target :
       {"/me/secret"sv, "/me/secret?x=1"sv, "/m%65/secret"sv, "/me/s%65cret"sv, "/%6De/secret"sv,
        "http://a/me/secret"sv, "HTTP://A/me/secret"sv, "/me//secret"sv, "//me/secret"sv,
        "/me/secret/"sv, "/ME/secret"sv, "/open/../me/secret"sv, "/open/%2e%2e/me/secret"sv,
        "/me%2Fsecret"sv, "/me/./secret"sv, "/me/secret;v=1"sv, "/me/secret%00"sv,
        "/me/secret#x"sv}) {
    for (const std::string_view method : {"GET"sv, "HEAD"sv}) {
      fixture f;
      const std::string reply =
          said(f, std::string(method) + ' ' + std::string(target) + " HTTP/1.1\r\nHost: a\r\n\r\n");
      CHECK(reply.starts_with("HTTP/1.1 4")); // 401, or no such path
      CHECK_EQ(f.state.served, 0u);
      CHECK_EQ(reply.starts_with("HTTP/1.1 401 "), f.state.asked == 1);
    }
  }
  fixture f; // the plain form with a credential does arrive
  CHECK(said(f, "GET /me/secret HTTP/1.1\r\nHost: a\r\nAuthorization: Bearer 7\r\n\r\n")
            .ends_with("\r\n\r\nsecret\n"));
  CHECK_EQ(f.state.served, 1u);
}

TEST_CASE("web filter over http/1.1: OPTIONS and a predicate answer without it, saying nothing") {
  fixture f;
  std::string reply = said(f, "OPTIONS /me/secret HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 405 "));
  CHECK(reply.find("secret") == reply.npos);
  reply = said(f, "OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 200 "));
  CHECK(reply.find("secret") == reply.npos);
  reply = said(f, "GET /me/typed HTTP/1.1\r\nHost: a\r\nAccept: image/png\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 406 "));
  CHECK_EQ(f.state.asked, 0u);
  reply = said(f, "GET /me/typed HTTP/1.1\r\nHost: a\r\nAccept: text/plain\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 401 ")); // one that the predicate lets by meets it
  CHECK_EQ(f.state.asked, 1u);
  CHECK_EQ(f.state.served, 0u);
}

// The refused request's body is itself a request with a good credential: were its bytes taken
// for the next request, the visitor's secret would come back.
TEST_CASE("web filter over http/1.1: a refused request's body is never the next request") {
  const std::string inner = "GET /me/secret HTTP/1.1\r\nHost: a\r\nAuthorization: Bearer 7\r\n\r\n";
  const std::string after = "GET /open HTTP/1.1\r\nHost: a\r\n\r\n";
  for (const bool chunked : {false, true}) {
    char size[16];
    const auto digits = std::to_chars(size, size + sizeof size, inner.size(), chunked ? 16 : 10);
    const std::string length(size, digits.ptr);
    fixture f;
    const std::string reply =
        said(f, "POST /me/notes HTTP/1.1\r\nHost: a\r\nAuthorization: Bearer 5\r\n" +
                    (chunked ? "Transfer-Encoding: chunked\r\n\r\n" + length + "\r\n" + inner +
                                   "\r\n0\r\n\r\n"
                             : "Content-Length: " + length + "\r\n\r\n" + inner) +
                    after);
    CHECK(reply.starts_with("HTTP/1.1 401 "));
    CHECK_EQ(count_of(reply, "secret"), 0u);
    CHECK_EQ(count_of(reply, "\r\n\r\nopen\n"), 1u); // the next one is answered
    CHECK_EQ(f.state.asked, 1u);
    CHECK_EQ(f.state.served, 0u);
  }
}

TEST_CASE("web filter over http/1.1: a refused request is not told to send its body") {
  fixture f;
  std::string head = "POST /me/notes HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\n"
                     "Content-Length: 1000\r\n";
  std::string reply = said(f, head + "Authorization: Bearer 5\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 401 "));
  CHECK_EQ(count_of(reply, "HTTP/1.1 100 "), 0u);
  reply = said(f, head + "Authorization: Bearer 7\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 100 ")); // a visitor is
  CHECK_EQ(f.state.served, 0u);              // and never sent it
}
