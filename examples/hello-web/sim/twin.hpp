// hello-web's simulated twin fixture (twin_test.cpp's header comment): hello.cpp, unchanged,
// on the simulated web host over the native stack, with a scripted DNS server, simulated NTP
// servers named "pool.ntp.org" (ntp_servers.hpp) and a client, on one segment with fixed
// seeds. Host 1 serves DNS, 2 the application, 4 is the client, 10 and up are the NTP
// servers. Shared by the hello_web_twin sources (twin_test.cpp, twin_metrics.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <initializer_list>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/status_line.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"
#include "now_json.hpp"
#include "ntp_servers.hpp"
#include "read_all.hpp"

namespace hello_twin {

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

// Whether `page` has lines matching `pattern` (ECMAScript, `^` and `$` at each line).
inline bool has(const std::string& page, const char* pattern) {
  return std::regex_search(page,
                           std::regex(pattern, std::regex::ECMAScript | std::regex::multiline));
}

// What the client saw: the status code, the head and the body. A code of 0: not ended yet;
// below 0, the client's get ended without a response (get: -1 no connection, -2 the request
// not sent, -3 no HTTP response).
struct reply {
  int code = 0;
  std::string head;
  std::string body;
  [[nodiscard]] bool has_field(std::string_view name) const {
    return head.find("\r\n" + std::string(name) + ": ") != std::string::npos;
  }
  [[nodiscard]] std::string field(std::string_view name) const {
    const std::string key = "\r\n" + std::string(name) + ": ";
    const auto at = head.find(key);
    if (at == std::string::npos)
      return {};
    const auto from = at + key.size();
    return head.substr(from, head.find("\r\n", from) - from);
  }
};

// GET `path` from the application, Connection: close, with `fields` ("Name: value\r\n"
// lines) if any, the response read to its end; `out->code` set however it ends (reply).
inline task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out,
                      std::string fields = {}) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s) {
    out->code = -1;
    co_return;
  }
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: hello\r\n" + fields + "Connection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status) {
    out->code = -2;
    co_return;
  }
  std::string text;
  co_await read_all(*s, pool, &text);
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 ")) {
    out->code = -3;
    co_return;
  }
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->head = text.substr(0, blank == std::string::npos ? text.size() : blank + 2);
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// Sends `text` (one or more requests, the last with Connection: close) on one connection
// and reads to its end: the raw responses.
inline task<void> converse(net::stack& client, buffer_pool& pool, std::string text,
                           std::string* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  co_await read_all(*s, pool, out);
}

// The application host's RTC (environment::rtc): its reading, or why there is none.
using rtc_reading = std::expected<std::int64_t, std::string_view>;

// The twin: the network, the DNS and NTP servers, and hello.cpp's app_main on host 2.
struct twin {
  // `rtc`: the application host's real-time clock; none by default (an unseeded clock).
  // `leased` false: the host starts without a DNS server, as an image before its lease;
  // lease() and give_up() then stand for DHCP. `arena_page`: the request arenas' page size
  // (the host option). `on_arenas`: the environment's hook before anything serves.
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {},
                std::initializer_list<ntp_role> roles = {},
                std::optional<rtc_reading> rtc = std::nullopt, bool leased = true,
                std::uint32_t arena_page = web_host::default_arena_page_bytes,
                void (*on_arenas)(alloc::arena_memory&) = nullptr)
      : env(random::key{seed, 2}), sim(seed, link) {
    env.rtc = rtc;
    env.arena_page_bytes = arena_page;
    env.on_arenas = on_arenas;
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(4);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    if (roles.size() != 0)
      servers.emplace(sim, script, 10, roles, servers_stop.token());
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    if (leased)
      env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the server, its connections, the NTP service, the DNS and NTP servers)
    // ends before the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) { return request_accepting(std::move(path), {}); }
  // GET `path` with `Accept: accept` (none when empty).
  reply request_accepting(std::string path, const std::string& accept) {
    reply out;
    std::string fields = accept.empty() ? std::string{} : "Accept: " + accept + "\r\n";
    REQUIRE(sim.run(get(sim.hosts[2]->net, client_pool, std::move(path), &out, std::move(fields)),
                    seconds(120)));
    CHECK_EQ(env.router->no_room, 0u); // every handler's frame fit its arena
    return out;
  }
  // The servers' time now, in Unix milliseconds.
  [[nodiscard]] std::int64_t servers_ms() const {
    return hello_twin::start_unix * 1000 + sim.ex.now().ns / 1'000'000;
  }
  // The simulated DHCP: a lease bound with host 1 as its DNS server and the application's
  // address `address`, or given up (neither), then the host's hook.
  void lease(io::ipv4_address address = addr(2)) {
    sim.hosts[1]->net.configure(with_address(address));
    env.dns_server = addr(1);
    env.address_changed();
  }
  void give_up() {
    sim.hosts[1]->net.configure(with_address(io::ipv4_address{}));
    env.dns_server = {};
    env.address_changed();
  }
  [[nodiscard]] ip::interface_config with_address(io::ipv4_address address) const {
    ip::interface_config c = sim.hosts[1]->net.interface();
    c.address = address;
    return c;
  }
  // Timers the network's executor fired while running `span` with nothing asked.
  std::uint64_t timers_fired_in(duration span) {
    const std::uint64_t before = sim.ex.stats().timers_fired;
    (void)sim.run_until([] { return false; }, span);
    return sim.ex.stats().timers_fired - before;
  }
  // Runs until the clock is set (the service's first step), at most `limit`.
  bool synchronize(duration limit = seconds(120)) {
    return sim.run_until([&] { return env.ntp->steps > 0; }, limit);
  }
  // The NTP servers stop answering (their hosts stay): the clock gets no more adjustments.
  void silence_servers() { servers_stop.source().request_cancel(); }
  [[nodiscard]] web::time_status status() const { return env.clock->status(); }
  // The status line a display would show now, on a display 128 columns wide (1024 pixels),
  // or 160 with `wide` (1280).
  std::string status_line(bool wide = false) {
    std::array<char, 160> out{};
    return std::string(
        env.status_line(env.status_part, std::span(out).first(wide ? out.size() : 128)));
  }
  // What the event log recorded so far (the drain given a millisecond to run), each as
  // "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    return hello_twin::logged_lines(env.log);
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
  // The client's: a get holds two at once (its request while it goes, then each read's), so
  // 64 hold the 24 requests the plain port serves at once and more.
  fixed_buffer_pool<4096, 64> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim; // IPv6 on every host (hello.cpp passes web::ipv6), no router
  std::optional<net::udp_socket> dns_socket;
  dns::testing::server_script script;
  io::cancel_source stop;
  // The NTP servers' stop: `stop`, or earlier silence_servers().
  io::linked_cancel_source servers_stop{stop.token()};
  std::optional<hello_twin::basic_ntp_servers<hello_twin::twin_network>> servers;
  int started = -1;
};

using reply_mode = dns::testing::server_script::reply;
inline constexpr std::initializer_list<ntp_role> four = {ntp_role::answer, ntp_role::answer,
                                                         ntp_role::answer, ntp_role::answer};

} // namespace hello_twin
