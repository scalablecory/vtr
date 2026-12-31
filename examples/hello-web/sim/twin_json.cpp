// hello-web's twin with JSON in and out (web-json, decision 0108 items 1 to 7): hello.cpp's
// items read as JSON, an item posted and read back, each refusal of a posted body (415,
// 400 with its RFC 9457 problem and pointer, 413 from the server's body limit) and 507 when
// the store is full. Host 2 serves the application, 4 is the client; one case under link
// faults.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"
#include "read_all.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

// What the client saw: the status code (0: no response), the head and the body.
struct reply {
  int code = 0;
  std::string head;
  std::string body;
  [[nodiscard]] std::string field(std::string_view name) const {
    const std::string key = "\r\n" + std::string(name) + ": ";
    const auto at = head.find(key);
    if (at == std::string::npos)
      return {};
    const auto from = at + key.size();
    return head.substr(from, head.find("\r\n", from) - from);
  }
};

// Sends `request` (one request, Connection: close) and reads the response to its end.
task<void> exchange(net::stack& client, buffer_pool& pool, std::string request, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  // In pool-buffer pieces: a body may be many times one buffer.
  for (std::size_t at = 0; at < request.size();) {
    vtr::lease req = pool.try_acquire();
    const std::size_t n = std::min<std::size_t>(req.tailroom(), request.size() - at);
    std::memcpy(req.append(static_cast<std::uint32_t>(n)).data(), request.data() + at, n);
    at += n;
    const auto sent = co_await io::write_all(*s, std::move(req), {}, io::flush);
    if (!sent.status)
      co_return;
  }
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    co_return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->head = text.substr(0, blank == std::string::npos ? text.size() : blank + 2);
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {})
      : env(random::key{seed, 2}), sim(seed, link) {
    sim.add_host(2);
    sim.add_host(4);
    env.stack = &sim.hosts[0]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply send(std::string request) {
    reply out;
    REQUIRE(
        sim.run(exchange(sim.hosts[1]->net, client_pool, std::move(request), &out), seconds(120)));
    return out;
  }
  reply get(std::string_view path) {
    return send("GET " + std::string(path) + " HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n");
  }
  reply post(std::string_view body, std::string_view type = "application/json") {
    std::string head = "POST /items HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n";
    if (!type.empty())
      head += "Content-Type: " + std::string(type) + "\r\n";
    return send(head + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" +
                std::string(body));
  }

  // The pools and the environment (which owns the application's) before the network.
  fixed_buffer_pool<4096, 8> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim; // IPv6 on every host (hello.cpp passes web::ipv6), no router
  io::cancel_source stop;
  int started = -1;
};

// The problem body hello.cpp's binding answers a bad item with.
std::string problem(std::string_view detail, std::string_view pointer) {
  return R"({"title":"Bad Request","status":400,"detail":")" + std::string(detail) +
         R"(","pointer":")" + std::string(pointer) + R"("})";
}

} // namespace

TEST_CASE("hello-web json twin: an item is JSON, and a posted one is answered 201 and kept") {
  twin t;
  REQUIRE(t.started == 0);
  const reply one = t.get("/items/1");
  CHECK_EQ(one.code, 200);
  CHECK_EQ(one.field("Content-Type"), "application/json");
  CHECK_EQ(one.body, R"({"id":1,"name":"serve"})");
  // An escaped character and a surrogate pair, each backslash written as \x5c.
  const reply made = t.post("{\"name\":\"demo \x5cu00e9 \x5cud83d\x5cude00\"}");
  CHECK_EQ(made.code, 201);
  CHECK_EQ(made.field("Content-Type"), "application/json");
  CHECK_EQ(made.body, "{\"id\":3,\"name\":\"demo \xc3\xa9 \xf0\x9f\x98\x80\"}");
  CHECK_EQ(t.get("/items/3").body, made.body);
  CHECK_EQ(t.get("/items/4").code, 404);
}

TEST_CASE("hello-web json twin: a posted item's request says it is reading its body, a quiet "
          "status before its end; a GET's has none") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.get("/items/1").code, 200);
  CHECK_EQ(t.post(R"({"name":"rope"})").code, 201);
  // Each request's start, then its records: the POST's is the quiet status, then its end.
  std::vector<std::vector<hello_twin::logged_op>> requests;
  for (const hello_twin::logged_op& op : hello_twin::logged_ops(t.env.log)) {
    if (op.what == log::kind::start && op.line.find(" /items") != std::string::npos)
      requests.push_back({op});
    else if (!requests.empty() && op.id == requests.back().front().id && !op.aside)
      requests.back().push_back(op); // not its acknowledgment
  }
  CHECK_EQ(requests.size(), 2u);
  REQUIRE(requests.size() == 2);
  CHECK_EQ(requests[0].size(), 2u);
  CHECK(requests[0].back().what == log::kind::done);
  CHECK_EQ(requests[1].size(), 3u);
  REQUIRE(requests[1].size() == 3);
  CHECK(requests[1][1].what == log::kind::progress);
  CHECK(requests[1][1].quiet);
  CHECK(requests[1][1].line.ends_with(" reading body"));
  CHECK(requests[1][2].what == log::kind::done);
}

TEST_CASE("hello-web json twin: /items lists the items to a GET, takes one with a POST and "
          "answers 405 to other methods") {
  twin t;
  const reply three = t.get("/items");
  CHECK_EQ(three.code, 200);
  CHECK_EQ(three.field("Content-Type"), "application/json");
  CHECK_EQ(three.body,
           R"([{"id":0,"name":"boot"},{"id":1,"name":"serve"},{"id":2,"name":"ship"}])");
  CHECK_EQ(t.post(R"({"name":"rope"})").body, R"({"id":3,"name":"rope"})");
  CHECK_EQ(t.get("/items").body, R"([{"id":0,"name":"boot"},{"id":1,"name":"serve"},)"
                                 R"({"id":2,"name":"ship"},{"id":3,"name":"rope"}])");
  const reply refused = t.send("DELETE /items HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n");
  CHECK_EQ(refused.code, 405);
  CHECK_EQ(refused.field("Allow"), "GET, POST, HEAD");
  // The longest list that the store holds: eight items, each name of 32 characters.
  const std::string longest(32, 'x');
  for (int i = 4; i < 8; ++i)
    CHECK_EQ(t.post(R"({"name":")" + longest + R"("})").code, 201);
  const reply full = t.get("/items");
  CHECK_EQ(full.code, 200);
  CHECK(full.body.ends_with(R"({"id":7,"name":")" + longest + R"("}])"));
}

TEST_CASE("hello-web json twin: a body that is not JSON's media type is 415") {
  twin t;
  CHECK_EQ(t.post(R"({"name":"a"})", "").code, 415);
  CHECK_EQ(t.post(R"({"name":"a"})", "text/plain").code, 415);
  CHECK_EQ(t.post(R"({"name":"a"})", "application/json; charset=iso-8859-1").code, 415);
  CHECK_EQ(t.env.router->unsupported_media, 3u);
  CHECK_EQ(t.get("/items/3").code, 404); // nothing was kept
}

TEST_CASE("hello-web json twin: a bad item is 400 with a problem naming the member") {
  twin t;
  const reply missing = t.post(R"({"id":1})");
  CHECK_EQ(missing.code, 400);
  CHECK_EQ(missing.field("Content-Type"), "application/problem+json");
  CHECK_EQ(missing.body, problem("required member missing", "/name"));
  CHECK_EQ(t.post(R"({"name":7})").body, problem("value of the wrong type", "/name"));
  CHECK_EQ(t.post(R"({"name":"a","id":-1})").body, problem("number out of range", "/id"));
  CHECK_EQ(t.post(R"({"name":"0123456789012345678901234567890123"})").body,
           problem("array or string too long", "/name"));
  // Cut off after a member's value: the object's pointer, its last member being whole.
  CHECK_EQ(t.post(R"({"name":"a")").body, problem("unexpected end of text", ""));
  CHECK_EQ(t.env.router->bad_request, 5u);
  CHECK_EQ(t.get("/items/3").code, 404);
}

TEST_CASE("hello-web json twin: a body past the server's limit is 413") {
  twin t;
  const reply big = t.send("POST /items HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n"
                           "Content-Type: application/json\r\nContent-Length: 1000000\r\n\r\n{");
  CHECK_EQ(big.code, 413);
  CHECK_EQ(t.get("/items/3").code, 404);
}

TEST_CASE("hello-web json twin: a body several times the connection buffer is read whole") {
  twin t;
  // 60,000 octets of JSON, mostly whitespace: over three 16 KB connection buffers, under
  // the server's 64 KiB max_body. The router pulls it into the request's arena.
  const std::string body = "{\"name\":\"big\"" + std::string(60000 - 14, ' ') + "}";
  REQUIRE(body.size() == 60000u);
  const reply made = t.post(body);
  CHECK_EQ(made.code, 201);
  CHECK_EQ(made.body, R"({"id":3,"name":"big"})");
  // Chunked, with no length declared: the arena span grows as pieces arrive.
  std::string chunked;
  for (std::size_t at = 0; at < body.size(); at += 7000) {
    const std::string piece = body.substr(at, 7000);
    char size[16];
    std::snprintf(size, sizeof size, "%zx\r\n", piece.size());
    chunked += size + piece + "\r\n";
  }
  const reply again =
      t.send("POST /items HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n"
             "Content-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n" +
             chunked + "0\r\n\r\n");
  CHECK_EQ(again.code, 201);
  CHECK_EQ(again.body, R"({"id":4,"name":"big"})");
}

TEST_CASE("hello-web json twin: a full store answers 507") {
  twin t;
  for (int i = 3; i < 8; ++i)
    CHECK_EQ(t.post(R"({"name":"x"})").code, 201);
  CHECK_EQ(t.post(R"({"name":"y"})").code, 507);
  CHECK_EQ(t.get("/items/7").body, R"({"id":7,"name":"x"})");
}

TEST_CASE("hello-web json twin: posts and reads survive loss and reordering") {
  for (std::uint64_t seed : {3u, 5u, 7u}) {
    twin t(seed, {.latency = microseconds(200),
                  .jitter = microseconds(400),
                  .loss = 0.05,
                  .duplicate = 0.02});
    CHECK_EQ(t.post(R"({"name":"lossy"})").code, 201);
    CHECK_EQ(t.get("/items/3").body, R"({"id":3,"name":"lossy"})");
  }
}
