// hello-web's simulated twin: hello.cpp, unchanged, on the simulated web host
// (platforms/web-host/sim) over the native stack, with a scripted DNS server
// (vtr/dns/testing/server.hpp), a scripted upstream for /now and a client, on one
// segment with fixed seeds; the link faults (loss, duplication, reordering) in their own
// cases. Host 1 serves DNS, 2 the application, 3 the upstream, 4 is the client. hello.cpp
// passes web::event_log: the host's events are in the environment's recording.
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/reports.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

// Whether the page names /fail's raise: demangled when built by GCC 14, mangled when built
// by Clang 20, whose constrained-parameter mangling (`Tk`) the toolchain's demangler (GCC
// 14's libstdc++) refuses, so the page shows the symbol as it is.
bool names_raise(const std::string& page) {
  return page.find("vtr::raise&lt;vtr::state_conflict&gt;(vtr::errc)+0x") != std::string::npos ||
         page.find("_ZN3vtr5raiseITkNS_12failure_kindENS_14state_conflictEEEvNS_4errcE+0x") !=
             std::string::npos;
}

// How the upstream answers.
enum class upstream_mode : std::uint8_t { answer, silent, absent };

// One upstream connection: the request read to its blank line, then a 200 with a Date
// field and no body (silent: nothing, until the client closes).
task<void> upstream_connection(net::legacy::tcp_stream s, buffer_pool& pool, upstream_mode mode,
                               io::cancel_token stop) {
  std::string seen;
  vtr::lease in = pool.try_acquire();
  while (seen.find("\r\n\r\n") == std::string::npos) {
    auto c = co_await s.read(std::move(in), stop);
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    seen.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
  }
  if (mode == upstream_mode::answer) {
    std::string text = "HTTP/1.1 200 OK\r\nDate: ";
    text.append(upstream_date).append("\r\nContent-Length: 0\r\n\r\n");
    vtr::lease out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    (void)co_await io::write_all(s, std::move(out), stop, io::write_option::flush);
  }
  (void)co_await s.read(std::move(in), stop); // until the client closes
}

task<void> upstream(net::legacy::tcp_listener& listener, buffer_pool& pool, exec::executor& ex,
                    upstream_mode mode, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, mode, stop));
  }
}

// What the client saw: the status code (0: no response) and the body.
struct reply {
  int code = 0;
  std::string body;
};

// GET `path` from the application, Connection: close, the response read to its end.
task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  vtr::lease in = pool.try_acquire();
  for (;;) {
    auto c = co_await s->read(std::move(in), {});
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      break;
    text.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
  }
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    co_return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// Sends `text` (one or more requests, the last with Connection: close) on one connection
// and reads to its end: the raw responses.
task<void> converse(net::stack& client, buffer_pool& pool, std::string text, std::string* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  vtr::lease in = pool.try_acquire();
  for (;;) {
    auto c = co_await s->read(std::move(in), {});
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      break;
    out->append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
  }
}

struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {},
                upstream_mode mode = upstream_mode::answer)
      : env(random::key{seed, 2}), sim(seed, link) {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    sim.add_host(4);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    script.hosts[0] = {"example.com", addr(3), 300};
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    if (mode != upstream_mode::absent) {
      listener.emplace(*net::legacy::tcp_listen(sim.hosts[2]->net, 80));
      sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, mode, stop.token()));
    }
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the server, its connections, the DNS server, the upstream) ends before
    // the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    CHECK_EQ(env.router->no_room, 0u); // every handler's frame fit its arena
    return out;
  }
  // What the event log recorded so far (the drain given a millisecond to run), each as
  // "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    std::vector<std::string> out;
    REQUIRE(env.log != nullptr);
    for (std::size_t i = 0; i < env.log->size(); ++i) {
      const log::record& r = (*env.log)[i];
      std::array<char, 256> buf{};
      out.push_back(std::string(1, log::level_letter(r.lvl())) + " " + std::string(r.cat().text()) +
                    " " + std::string(env.log->message(i, buf)));
    }
    return out;
  }
  // The first recorded line that starts with `prefix`, or empty.
  std::string logged_line(std::string_view prefix) {
    for (const std::string& line : logged())
      if (line.starts_with(prefix))
        return line;
    return {};
  }

  // The pools and the environment (which owns the application's pools) before the
  // network: its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> upstream_pool, client_pool;
  web::sim_host::environment env;
  net::testing::sim_network sim;
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listener;
  dns::testing::server_script script;
  io::cancel_source stop;
  int started = -1;
};

using reply_mode = dns::testing::server_script::reply;

} // namespace

TEST_CASE("hello-web twin: the greeting and the items answer, an unknown item is 404") {
  twin t;
  REQUIRE(t.started == 0);
  const auto hi = t.request("/");
  CHECK_EQ(hi.code, 200);
  CHECK_EQ(hi.body, "Hello from vtr!\n"sv);
  const auto one = t.request("/items/1");
  CHECK_EQ(one.code, 200);
  CHECK_EQ(one.body, "serve"sv);
  CHECK_EQ(t.request("/items/7").code, 404);
  CHECK_EQ(t.request("/nowhere").code, 404);
  CHECK_EQ(t.env.fetches->gets, 0u); // no fetch but /now's
}

TEST_CASE("hello-web twin: /fail is the error page with the failure and its named trace, and "
          "the server serves the next request on the same and on a new connection") {
  twin t;
  std::string text;
  REQUIRE(t.sim.run(converse(t.sim.hosts[3]->net, t.client_pool,
                             "GET /fail HTTP/1.1\r\nHost: hello\r\n\r\n"
                             "GET /items/0 HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n",
                             &text),
                    seconds(120)));
  CHECK(text.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(text.find("Content-Type: text/html; charset=utf-8\r\n") != std::string::npos);
  CHECK(text.find("<title>500 Internal Server Error</title>") != std::string::npos);
  CHECK(text.find("exception: vtr::state_conflict\n") != std::string::npos);
  CHECK(text.find("what: closed\n") != std::string::npos);
  // The raise and the handler that raised, by name (the twin exports its symbols).
  CHECK(names_raise(text));
  CHECK(text.find(" fail()+0x") != std::string::npos);
  CHECK(text.ends_with("boot"));                  // the next request, on the same connection
  CHECK_EQ(t.request("/items/2").body, "ship"sv); // and on a new one
  CHECK_EQ(t.env.router->failures, 1u);
}

TEST_CASE("hello-web twin: /fail/plain shows the application's exception, escaped, and the "
          "trace of its throw, as text when asked") {
  twin t;
  std::string text;
  REQUIRE(t.sim.run(converse(t.sim.hosts[3]->net, t.client_pool,
                             "GET /fail/plain HTTP/1.1\r\nHost: hello\r\nAccept: text/plain\r\n"
                             "Connection: close\r\n\r\n",
                             &text),
                    seconds(120)));
  CHECK(text.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(text.find("Content-Type: text/plain; charset=utf-8\r\n") != std::string::npos);
  CHECK(text.find("exception: oops\n") != std::string::npos);
  CHECK(text.find("what: <oops> & \"why\"\n") != std::string::npos);
  // The application's own throw, by name: the handler that threw it is the first frame.
  CHECK(text.find("trace (the throw first):\n  #0 0x") != std::string::npos);
  CHECK(text.find(" fail_plain()+0x") != std::string::npos);
  std::string html;
  REQUIRE(t.sim.run(converse(t.sim.hosts[3]->net, t.client_pool,
                             "GET /fail/plain HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n",
                             &html),
                    seconds(120)));
  CHECK(html.find("what: &lt;oops&gt; &amp; &quot;why&quot;\n") != std::string::npos);
  CHECK(html.find("<oops>") == std::string::npos);
}

TEST_CASE("hello-web twin: /now answers the upstream's Date, found by name") {
  twin t;
  const auto now = t.request("/now");
  CHECK_EQ(now.code, 200);
  CHECK_EQ(now.body, upstream_date);
  CHECK_EQ(t.script.queries, 1u);
  CHECK_EQ(t.env.fetches->ok, 1u);
}

TEST_CASE("hello-web twin: /now is 502 when the name does not exist (NXDOMAIN)") {
  twin t;
  t.script.hosts[0] = {"other.test", addr(3), 300};
  CHECK_EQ(t.request("/now").code, 502);
}

TEST_CASE("hello-web twin: /now is 504 when the DNS server never answers") {
  twin t;
  t.script.mode = reply_mode::silent;
  const instant start = t.sim.ex.now();
  CHECK_EQ(t.request("/now").code, 504);
  CHECK(t.sim.ex.now() - start >= seconds(6)); // the resolver's two rounds, 2 s then 4 s
}

TEST_CASE("hello-web twin: /now is 502 when the DNS answer is truncated or a failure") {
  {
    twin t;
    t.script.mode = reply_mode::truncated;
    CHECK_EQ(t.request("/now").code, 502);
  }
  {
    twin t;
    t.script.mode = reply_mode::server_failure;
    CHECK_EQ(t.request("/now").code, 502);
  }
}

TEST_CASE("hello-web twin: /now is 502 when the upstream refuses the connection") {
  twin t(1, {}, upstream_mode::absent);
  CHECK_EQ(t.request("/now").code, 502);
}

TEST_CASE("hello-web twin: /now is 504 when the upstream never answers") {
  twin t(1, {}, upstream_mode::silent);
  CHECK_EQ(t.request("/now").code, 504);
}

namespace {
task<void> get_into(net::stack& client, buffer_pool& pool, reply* out, int* left) {
  co_await get(client, pool, "/now", out);
  --*left;
}
} // namespace

TEST_CASE("hello-web twin: four /now requests at once are each answered from the upstream") {
  twin t;
  reply replies[4];
  int left = 4;
  for (auto& r : replies)
    t.sim.ex.spawn(get_into(t.sim.hosts[3]->net, t.client_pool, &r, &left));
  REQUIRE(t.sim.run_until([&] { return left == 0; }, seconds(60)));
  for (const auto& r : replies) {
    CHECK_EQ(r.code, 200);
    CHECK_EQ(r.body, upstream_date);
  }
  CHECK_EQ(t.env.fetches->ok, 4u);
  CHECK_EQ(t.env.router->no_room, 0u);
}

TEST_CASE("hello-web twin: on a lossy, duplicating, reordering link every request is answered") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin t(seed, faults);
    CHECK_EQ(t.request("/").code, 200);
    const auto now = t.request("/now");
    CHECK_EQ(now.code, 200);
    CHECK_EQ(now.body, upstream_date);
  }
}

TEST_CASE("hello-web twin: a stop while /now waits on the upstream ends the request at once") {
  twin t(1, {}, upstream_mode::silent);
  reply r;
  int left = 1;
  t.sim.ex.spawn(get_into(t.sim.hosts[3]->net, t.client_pool, &r, &left));
  REQUIRE(t.sim.run_until([&] { return t.env.fetches->gets == 1; }, seconds(5)));
  const instant stopped = t.sim.ex.now();
  t.stop.request_cancel();
  REQUIRE(t.sim.run_until([&] { return t.env.server->active == 0; }, seconds(5)));
  CHECK(t.sim.ex.now() - stopped < seconds(2)); // not the client's head timeout
  CHECK_EQ(t.env.fetches->failed, 1u);
}

TEST_CASE("hello-web twin: the event log records each request, its level by its status") {
  twin t;
  CHECK_EQ(t.request("/").code, 200);
  CHECK_EQ(t.request("/items/9").code, 404);
  const std::string ok = t.logged_line("I http GET / HTTP/1.1 200 ");
  const std::string missing = t.logged_line("N http GET /items/9 HTTP/1.1 404 ");
  CHECK(!ok.empty());
  CHECK(!missing.empty());
  CHECK(ok.ends_with(" us") || ok.ends_with(" ms") || ok.ends_with(" ns")); // the duration
}

TEST_CASE("hello-web twin: a handler's throw is logged as an error, and later requests as "
          "before") {
  twin t;
  CHECK_EQ(t.request("/fail").code, 500);
  CHECK_EQ(t.request("/items/0").code, 200);
  CHECK(!t.logged_line("E http GET /fail HTTP/1.1 threw: 500 ").empty());
  CHECK(!t.logged_line("I http GET /items/0 HTTP/1.1 200 ").empty());
}

TEST_CASE("hello-web twin: /now's lookup is logged with the address it found") {
  twin t;
  CHECK_EQ(t.request("/now").code, 200);
  CHECK_EQ(t.logged_line("I dns "), "I dns example.com → 10.0.0.3"sv);
  CHECK(!t.logged_line("I http GET /now HTTP/1.1 200 ").empty()); // a coroutine route
  CHECK(t.logged_line("E http ").empty()); // reported once, when its await ended
}

TEST_CASE("hello-web twin: a failed lookup is logged as a warning with its answer") {
  twin t;
  t.script.hosts[0] = {"other.test", addr(3), 300};
  CHECK_EQ(t.request("/now").code, 502);
  CHECK_EQ(t.logged_line("W dns "), "W dns example.com: no such name"sv);
  CHECK(!t.logged_line("W http GET /now HTTP/1.1 502 ").empty());
}

TEST_CASE("hello-web twin: the event log's DNS and TLS hooks are cleared when its host ends") {
  {
    twin t;
    CHECK(web_host::dns_hook.answered != nullptr);
    CHECK(web_host::tls_hook.handshake != nullptr);
  }
  CHECK(web_host::dns_hook.answered == nullptr);
  CHECK(web_host::tls_hook.handshake == nullptr);
  CHECK(web_host::tls_hook.failed == nullptr);
}
