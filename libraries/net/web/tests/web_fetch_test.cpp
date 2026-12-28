// web::basic_fetcher over the native stack on a simulated segment: a name resolved by the
// scripted DNS server (vtr/dns/testing/server.hpp) and a scripted upstream that answers,
// sends what is not HTTP, says nothing, sends too much or hangs up; each way a get ends,
// the arena holding what it keeps, and a stop that ends it at once. bind.hpp comes before
// fetch.hpp so that GCC's -Wshadow sees fetch.hpp's parameters after `web::arena` exists.
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/fetch.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;
using fetcher_type = web::basic_fetcher<connector_type, exec::executor>;
using hooked_fetcher_type = web::basic_fetcher<connector_type, exec::executor, web::fetch_hook>;
// Without a hook the fetcher holds none: it is the hooked one less the hook's words.
static_assert(sizeof(fetcher_type) + sizeof(web::fetch_hook) <= sizeof(hooked_fetcher_type));

// How the upstream answers each connection.
// large: 10000 bytes after a Content-Length that says so; unframed: the same bytes with
// no length, the body ended by the close.
// late_hang_up: says nothing for 5 s, then closes.
enum class upstream_mode : std::uint8_t {
  answer,
  garbage,
  silent,
  large,
  unframed,
  hang_up,
  late_hang_up
};

constexpr std::string_view answer_text =
    "HTTP/1.1 200 OK\r\nDate: Mon, 14 Dec 2026 12:00:00 GMT\r\n"
    "Content-Length: 9\r\n\r\n12:00:00\n";
constexpr std::string_view garbage_text = "NOT HTTP AT ALL\r\n\r\n";
constexpr std::string_view large_text = "HTTP/1.1 200 OK\r\nContent-Length: 10000\r\n\r\n";
constexpr std::string_view unframed_text = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n";

// The upstream on one connection: the request read to its blank line, then the mode's
// answer.
task<void> upstream_connection(net::legacy::tcp_stream s, buffer_pool& pool, exec::executor& ex,
                               upstream_mode mode, std::string_view* seen_host,
                               io::cancel_token stop) {
  vtr::lease in = pool.try_acquire();
  while (true) {
    auto c = co_await s.read(std::move(in), stop);
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    const std::string_view text(reinterpret_cast<const char*>(in.bytes().data()), in.size());
    if (text.find("\r\n\r\n") != std::string_view::npos) {
      const auto at = text.find("Host: ");
      if (at != std::string_view::npos && seen_host != nullptr) {
        static char host[64];
        const auto end = text.find("\r\n", at);
        const auto n = std::min<std::size_t>(end - at - 6, sizeof host);
        std::memcpy(host, text.data() + at + 6, n);
        *seen_host = {host, n};
      }
      break;
    }
  }
  if (mode == upstream_mode::silent) {
    (void)co_await s.read(std::move(in), stop); // until the client gives up
    co_return;
  }
  if (mode == upstream_mode::late_hang_up)
    (void)co_await ex.sleep_for(seconds(5), stop);
  if (mode == upstream_mode::hang_up || mode == upstream_mode::late_hang_up) {
    s.close();
    co_return;
  }
  const std::string_view text = mode == upstream_mode::answer    ? answer_text
                                : mode == upstream_mode::garbage ? garbage_text
                                : mode == upstream_mode::large   ? large_text
                                                                 : unframed_text;
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(out), stop, io::write_option::flush);
  if (mode == upstream_mode::large || mode == upstream_mode::unframed) {
    for (int i = 0; i < 10 && !stop.requested(); ++i) { // as much as the client reads
      vtr::lease more = pool.try_acquire();
      std::memset(more.append(1000).data(), 'x', 1000);
      if (!(co_await io::write_all(s, std::move(more), stop)).status)
        break;
    }
    if (mode == upstream_mode::unframed) {
      s.close();
      co_return;
    }
  }
  (void)co_await s.read(std::move(in), stop); // until the client closes
}

task<void> upstream(net::legacy::tcp_listener& listener, buffer_pool& pool, exec::executor& ex,
                    const upstream_mode& mode, std::string_view* seen_host, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, ex, mode, seen_host, stop));
  }
}

// Host 1 serves DNS, host 2 fetches, host 3 is the upstream on ports 80 and 8080.
struct lab {
  lab() {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    script.hosts[0] = {"time.test", addr(3), 300};
    for (std::uint16_t port : {std::uint16_t{80}, std::uint16_t{8080}}) {
      auto& listener = listeners[port == 80 ? 0 : 1];
      listener.emplace(*net::legacy::tcp_listen(sim.hosts[2]->net, port));
      sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, mode, &seen_host, stop.token()));
    }
    sockets.s = &sim.hosts[1]->net;
    streams = net::legacy::tcp_stream_source(net::tcp_stream_source{&sim.hosts[1]->net});
    const io::ipv4_endpoint server{addr(1), dns::server_port};
    resolver.set_servers(std::span(&server, 1));
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  web::fetched get(const char* host, std::uint16_t port = 80, io::cancel_token token = {}) {
    web::fetched out;
    REQUIRE(sim.run(run_get(*this, host, port, token, &out), seconds(120)));
    return out;
  }
  static task<void> run_get(lab& self, const char* host, std::uint16_t port, io::cancel_token token,
                            web::fetched* out) {
    *out = co_await self.fetcher.get(host, port, "/", self.arena, token);
  }

  net::testing::sim_network sim;
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<4096, 8> client_pool;
  fixed_buffer_pool<4096, 16> upstream_pool;
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listeners[2];
  dns::testing::server_script script;
  upstream_mode mode = upstream_mode::answer;
  std::string_view seen_host;
  net::legacy::udp_socket_source sockets{net::udp_socket_source{nullptr}};
  net::legacy::tcp_stream_source streams;
  io::cancel_source stop;
  resolver_type resolver{sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{5, 5}}};
  connector_type connector{resolver, streams, sim.ex};
  fetcher_type fetcher{connector, sim.ex, client_pool};
  hooked_fetcher_type hooked{connector, sim.ex, client_pool}; // the hook's cases
  alignas(16) std::byte arena_bytes[alloc::arena::header_bytes + 8192]{};
  alloc::arena arena{arena_bytes};
  [[nodiscard]] bool in_arena(const void* p) const noexcept {
    const auto* b = static_cast<const std::byte*>(p);
    return b >= arena_bytes && b < arena_bytes + sizeof arena_bytes;
  }
};

} // namespace

TEST_CASE("web fetch: a get by name gives the status, the Date field and the body, in the arena") {
  lab t;
  const auto got = t.get("time.test");
  REQUIRE(got.status == web::fetch_status::ok);
  CHECK_EQ(got.code, 200);
  CHECK(got.body == "12:00:00\n"sv);
  CHECK(got.date == "Mon, 14 Dec 2026 12:00:00 GMT"sv);
  CHECK(t.in_arena(got.body.data()));
  CHECK(t.in_arena(got.date.data()));
  CHECK(t.seen_host == "time.test"sv);
  CHECK_EQ(t.fetcher.stats().ok, 1u);
  CHECK_EQ(t.client_pool.available(), t.client_pool.count()); // both buffers back
}

TEST_CASE("web fetch: a port other than 80 is sent in the Host field") {
  lab t;
  const auto got = t.get("time.test", 8080);
  REQUIRE(got.status == web::fetch_status::ok);
  CHECK(t.seen_host == "time.test:8080"sv);
}

TEST_CASE("web fetch: the connector's outcomes come through: not found, resolver timeout and "
          "failure, refused") {
  {
    lab t;
    CHECK(t.get("nowhere.test").status == web::fetch_status::name_not_found);
  }
  {
    lab t;
    t.script.mode = dns::testing::server_script::reply::silent;
    CHECK(t.get("time.test").status == web::fetch_status::resolver_timeout);
  }
  {
    lab t;
    t.script.mode = dns::testing::server_script::reply::server_failure;
    CHECK(t.get("time.test").status == web::fetch_status::resolver_failure);
  }
  {
    lab t;
    CHECK(t.get("time.test", 9).status == web::fetch_status::connect_failed);
  }
}

TEST_CASE("web fetch: an answer that is not HTTP is bad_response") {
  lab t;
  t.mode = upstream_mode::garbage;
  CHECK(t.get("time.test").status == web::fetch_status::bad_response);
  CHECK_EQ(t.fetcher.stats().failed, 1u);
}

TEST_CASE("web fetch: an upstream that hangs up before answering is bad_response") {
  lab t;
  t.mode = upstream_mode::hang_up;
  CHECK(t.get("time.test").status == web::fetch_status::bad_response);
}

TEST_CASE("web fetch: a body over max_body is too_large") {
  lab t;
  t.mode = upstream_mode::large;
  CHECK(t.get("time.test").status == web::fetch_status::too_large);
  CHECK_EQ(t.client_pool.available(), t.client_pool.count());
}

TEST_CASE("web fetch: a body with no length that runs past max_body is too_large") {
  lab t;
  t.mode = upstream_mode::unframed;
  CHECK(t.get("time.test").status == web::fetch_status::too_large);
  CHECK_EQ(t.client_pool.available(), t.client_pool.count());
}

namespace {
task<void> get_with(fetcher_type& fetch, alloc::arena& arena, web::fetched* out) {
  *out = co_await fetch.get("time.test", 80, "/", arena, {});
}
} // namespace

TEST_CASE("web fetch: a fetcher whose config is not valid asks nothing: invalid_request") {
  lab t;
  web::fetch_config bad;
  bad.max_body = 0;
  fetcher_type fetch(t.connector, t.sim.ex, t.client_pool, bad);
  web::fetched got;
  REQUIRE(t.sim.run(get_with(fetch, t.arena, &got), seconds(10)));
  CHECK(got.status == web::fetch_status::invalid_request);
  CHECK_EQ(t.script.queries, 0u);
}

namespace {
task<void> get_target(lab& t, const char* host, std::string_view target, web::fetched* out) {
  *out = co_await t.fetcher.get(host, 80, target, t.arena, {});
}
} // namespace

TEST_CASE("web fetch: a target the client refuses is invalid_request, nothing sent") {
  for (const std::string_view target : {"/a b"sv, ""sv, "/\x7f"sv, "/a\r\nX: 1"sv}) {
    lab t;
    web::fetched got;
    REQUIRE(t.sim.run(get_target(t, "time.test", target, &got), seconds(30)));
    CHECK(got.status == web::fetch_status::invalid_request);
    CHECK_EQ(t.fetcher.stats().client.requests, 0u);
    CHECK_EQ(t.client_pool.available(), t.client_pool.count());
  }
}

TEST_CASE("web fetch: a pool with no buffer for the request is no_resources") {
  lab t;
  std::vector<vtr::lease> held; // every client buffer, so the request finds none
  for (vtr::lease l = t.client_pool.try_acquire(); !l.empty(); l = t.client_pool.try_acquire())
    held.push_back(std::move(l));
  CHECK(t.get("time.test").status == web::fetch_status::no_resources);
  held.clear();
  CHECK(t.get("time.test").status == web::fetch_status::ok); // the same fetcher, afterwards
}

TEST_CASE("web fetch: an upstream that never answers is timed_out at the client's head timeout") {
  lab t;
  t.mode = upstream_mode::silent;
  const instant start = t.sim.ex.now();
  CHECK(t.get("time.test").status == web::fetch_status::timed_out);
  const duration took = t.sim.ex.now() - start;
  CHECK(took >= web::fetch_config{}.client.head_timeout);
  CHECK(took < web::fetch_config{}.client.head_timeout + seconds(2));
}

namespace {
task<void> stop_after(exec::executor& ex, io::cancel_source& src, duration after) {
  (void)co_await ex.sleep_for(after);
  src.request_cancel();
}
} // namespace

TEST_CASE("web fetch: a stop while the upstream says nothing ends the get at once, canceled") {
  lab t;
  t.mode = upstream_mode::silent;
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, seconds(1)));
  const instant start = t.sim.ex.now();
  CHECK(t.get("time.test", 80, caller.token()).status == web::fetch_status::canceled);
  CHECK(t.sim.ex.now() - start < seconds(2));
  CHECK_EQ(t.client_pool.available(), t.client_pool.count());
}

// A get's failure is a timeout only when its own client's deadline passed, not another
// get's of the same fetcher meanwhile (a gateway's 504 instead of its 502).
namespace {
// Waits `after`, sets the upstream's mode for the connections it accepts next, then gets.
task<void> get_into(lab& t, duration after, upstream_mode mode, std::uint16_t port,
                    web::fetched* out, bool* done) {
  (void)co_await t.sim.ex.sleep_for(after);
  t.mode = mode;
  *out = co_await t.fetcher.get("time.test", port, "/", t.arena, {});
  *done = true;
}
} // namespace

TEST_CASE("web fetch: a get that fails while another times out is bad_response") {
  lab t;
  web::fetched first, second;
  bool first_done = false, second_done = false;
  // The first times out at the head timeout (10 s); the second starts at 8 s and is hung up
  // on at about 13 s.
  t.sim.ex.spawn(get_into(t, {}, upstream_mode::silent, 80, &first, &first_done));
  t.sim.ex.spawn(get_into(t, seconds(8), upstream_mode::late_hang_up, 8080, &second, &second_done));
  REQUIRE(t.sim.run_until([&] { return first_done && second_done; }, seconds(60)));
  CHECK(first.status == web::fetch_status::timed_out);
  CHECK(second.status == web::fetch_status::bad_response);
  CHECK_EQ(t.fetcher.stats().client.timeouts, 1u); // each get's counters summed at its end
  CHECK_EQ(t.fetcher.stats().client.requests, 2u);
}

TEST_CASE("web fetch: an arena without room for the body is too_large") {
  lab t;
  void* fill = t.arena.allocate(8192 - 1024, 1); // room for the head, not for max_body
  REQUIRE(fill != nullptr);
  CHECK(t.get("time.test").status == web::fetch_status::too_large);
}

namespace {
// What a fetch_hook heard, in order: each call's name and what it was given.
struct heard {
  std::vector<std::string> calls;
  web::cause parent{};
  std::string host, target;
  std::uint16_t port = 0;
  std::uint32_t ended_id = 0;
  std::optional<web::fetch_status> ended_status; // null: ended with nothing
  static web::fetch_trace started(void* self, web::cause parent, const char* host,
                                  std::uint16_t port, std::string_view target) noexcept {
    auto* h = static_cast<heard*>(self);
    h->calls.emplace_back("started");
    h->parent = parent;
    h->host = host;
    h->port = port;
    h->target = std::string(target);
    return {.id = 41, .parent = parent.id, .started_ns = 7};
  }
  static void stepped(void* self, web::fetch_trace& trace, web::fetch_step step) noexcept {
    auto* h = static_cast<heard*>(self);
    h->calls.emplace_back(step == web::fetch_step::connected && trace.id == 41 ? "connected"
                                                                               : "other step");
  }
  static void ended(void* self, web::fetch_trace& trace, const web::fetched* got) noexcept {
    auto* h = static_cast<heard*>(self);
    h->calls.emplace_back("ended");
    h->ended_id = trace.id;
    h->ended_status = got != nullptr ? std::optional(got->status) : std::nullopt;
  }
  // Each connect wait's deadline, as the time from when it was told (`world`'s clock).
  sim::world* world = nullptr;
  std::vector<time::duration> connect_left;
  static void connect_waiting(void* self, web::fetch_trace& trace,
                              time::instant until) noexcept {
    auto* h = static_cast<heard*>(self);
    h->calls.emplace_back(trace.id == 41 ? "connect waits" : "other wait");
    if (h->world != nullptr)
      h->connect_left.push_back(until - h->world->now());
  }
  web::fetch_hook hook() noexcept { return {this, &started, &stepped, &ended, &connect_waiting}; }
};
task<void> get_caused(lab& t, const char* host, std::uint16_t port, web::cause parent,
                      web::fetched* out) {
  *out = co_await t.hooked.get(host, port, "/a?b", t.arena, {}, parent);
}
} // namespace

TEST_CASE("web fetch: a hook hears a get's start with its cause, its connection and its end "
          "once, with what it gave") {
  lab t;
  heard h;
  t.hooked.report_to(h.hook());
  web::fetched got;
  REQUIRE(t.sim.run(get_caused(t, "time.test", 8080, web::cause{12}, &got), seconds(120)));
  REQUIRE(got.status == web::fetch_status::ok);
  CHECK(h.calls ==
        std::vector<std::string>{"started", "connect waits", "connected", "ended"});
  CHECK_EQ(h.parent.id, 12u);
  CHECK(h.host == "time.test");
  CHECK_EQ(h.port, 8080u);
  CHECK(h.target == "/a?b");
  CHECK_EQ(h.ended_id, 41u); // the trace started gave, carried to the end
  REQUIRE(h.ended_status.has_value());
  CHECK(*h.ended_status == web::fetch_status::ok);
}

namespace {
// A connector that records the context each connect is given (none_given for none) and
// connects through the lab's.
constexpr std::uint32_t none_given = ~std::uint32_t{0};
struct context_connector {
  using stream_type = connector_type::stream_type;
  connector_type* inner;
  std::vector<std::uint32_t> given;
  auto connect(const char* host, std::uint16_t port, io::cancel_token stop) {
    given.push_back(none_given);
    return inner->connect(host, port, stop);
  }
  auto connect(const char* host, std::uint16_t port, io::cancel_token stop, web::cause parent) {
    given.push_back(parent.id);
    return inner->connect(host, port, stop);
  }
};
template <class Fetcher>
task<void> get_through(Fetcher& fetcher, lab& t, web::cause parent, web::fetched* out) {
  *out = co_await fetcher.get("time.test", 80, "/", t.arena, {}, parent);
}
} // namespace

TEST_CASE("web fetch: a reported get gives its connect its own operation, the lookups' parent; "
          "a get that reports nothing gives none") {
  lab t;
  heard h;
  context_connector connector{&t.connector, {}};
  web::basic_fetcher<context_connector, exec::executor, web::fetch_hook> hooked{connector, t.sim.ex,
                                                                                t.client_pool};
  hooked.report_to(h.hook());
  web::fetched got;
  REQUIRE(t.sim.run(get_through(hooked, t, web::cause{12}, &got), seconds(120)));
  CHECK(got.status == web::fetch_status::ok);
  // The get's operation (the trace its hook's started gave), not the cause the handler gave.
  CHECK(connector.given == std::vector<std::uint32_t>{41});

  lab u; // a fresh upstream and pools for the get that reports nothing
  context_connector unhooked{&u.connector, {}};
  web::basic_fetcher<context_connector, exec::executor> plain{unhooked, u.sim.ex, u.client_pool};
  web::fetched plain_got;
  REQUIRE(u.sim.run(get_through(plain, u, web::cause{12}, &plain_got), seconds(120)));
  CHECK_EQ(static_cast<int>(plain_got.status), static_cast<int>(web::fetch_status::ok));
  CHECK(unhooked.given == std::vector<std::uint32_t>{none_given});
}

TEST_CASE("web fetch: a reported get's connect is its watch: the hook hears the SYN-ACK's wait "
          "until the initial RTO; a connector without connect_watched tells none") {
  lab t;
  heard h;
  h.world = &t.sim.w;
  t.hooked.report_to(h.hook());
  web::fetched got;
  REQUIRE(t.sim.run(get_caused(t, "time.test", 80, web::cause{12}, &got), seconds(120)));
  REQUIRE(got.status == web::fetch_status::ok);
  CHECK(h.connect_left == std::vector<time::duration>{tcp::config{}.rto_initial});

  lab u; // context_connector has no connect_watched: nothing to watch
  heard other;
  context_connector connector{&u.connector, {}};
  web::basic_fetcher<context_connector, exec::executor, web::fetch_hook> hooked{connector, u.sim.ex,
                                                                                u.client_pool};
  hooked.report_to(other.hook());
  web::fetched other_got;
  REQUIRE(u.sim.run(get_through(hooked, u, web::cause{12}, &other_got), seconds(120)));
  CHECK(other.calls == std::vector<std::string>{"started", "connected", "ended"});
}

TEST_CASE("web fetch: a get that never connects is heard to start and end, with no step") {
  lab t;
  heard h;
  t.hooked.report_to(h.hook());
  web::fetched got;
  REQUIRE(t.sim.run(get_caused(t, "nowhere.test", 80, web::cause{}, &got), seconds(120)));
  CHECK(got.status == web::fetch_status::name_not_found);
  CHECK(h.calls == std::vector<std::string>{"started", "ended"});
  CHECK_EQ(h.parent.id, 0u); // none given
  REQUIRE(h.ended_status.has_value());
  CHECK(*h.ended_status == web::fetch_status::name_not_found);
}
