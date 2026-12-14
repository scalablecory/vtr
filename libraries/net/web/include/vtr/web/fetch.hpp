// A GET from a web server given by name, for a coroutine handler: the name resolved and
// connected to through a connector (dns::connector, or anything with its connect()), a
// fresh http::client on that connection, the response's status, Date field and body
// copied into the caller's arena, the connection closed. Nothing outlives one get: an
// http::client is single-flight and spent by a failure, so each get has its own, and two
// handlers fetching at once share nothing but the pool.
//
// Every way a get ends is a value the handler branches on (decision 0096 item 4.1): the
// name, the resolver, the connection, the response (malformed, cut short, too large or
// too slow) or the caller's stop. A handler answering for an upstream maps them to its own
// statuses (a gateway: 502 for most, 504 for a timeout; RFC 9110 15.6.3 and 15.6.5).
//
//   web::handler_task<std::string_view> now(web::fetcher& net, web::arena& arena,
//                                           vtr::io::cancel_token stop) {
//     auto got = co_await net.get("time.example", 80, "/", arena, stop);
//     co_return got.status == web::fetch_status::ok ? got.body : "unknown\n";
//   }
//
// The connection's streams must report failures as values (the `legacy` sources), as
// http::client and dns::stream_source take them until they convert (decision 0096).
#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vtr/allocators/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/http/client.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::web {

// How a get ended.
enum class fetch_status : std::uint8_t {
  ok,               // a response, whatever its status (`fetched::code`), its body whole
  name_not_found,   // the name does not exist or has no address
  resolver_timeout, // no DNS server answered in time
  resolver_failure, // the DNS servers failed, or none is known yet
  connect_failed,   // every address refused or did not answer in time
  bad_response,     // not HTTP, closed or reset early, or a head the arena cannot hold
  too_large,        // a body over fetch_config::max_body, or no arena room for it
  timed_out,        // the request or response took longer than the client's timeouts
  no_resources,     // no buffer for the request or the response
  canceled,         // the caller's stop
};

// What a get gave. `date` and `body` are in the caller's arena (empty unless ok).
struct fetched {
  fetch_status status = fetch_status::canceled;
  std::uint16_t code = 0; // the response's status code (ok only)
  std::string_view date;  // its Date field, empty without one
  std::string_view body;  // its body
};

// A fetcher's settings: the client's (its timeouts bound each get after the connect) and
// the largest body a get keeps.
struct fetch_config {
  http::client_config client = [] {
    http::client_config c;
    c.head_timeout = time::seconds(10);
    c.read_timeout = time::seconds(10);
    c.write_timeout = time::seconds(10);
    c.body_timeout = time::seconds(10);
    return c;
  }();
  std::uint32_t max_body = 4096;
  [[nodiscard]] constexpr bool valid() const noexcept { return client.valid() && max_body > 0; }
};

// Counters across gets.
struct fetch_stats {
  std::uint64_t gets = 0, ok = 0, failed = 0;
  http::client_stats client{}; // every get's client, summed
};

// Gets over `Connector` (dns::connector over a host's resolver and stream source) with
// `Timers`; each get's two buffers (request and response) come from `pool`, whose
// buffers must hold a response head and fetch_config's request head. The connector,
// timers and pool must outlive the fetcher; one fetcher serves any number of concurrent
// gets on its core.
template <class Connector, io::timer_service Timers>
class basic_fetcher {
public:
  using stream_type = typename Connector::stream_type;

  basic_fetcher(Connector& connector, Timers& timers, buffer_pool& pool,
                const fetch_config& cfg = {}) noexcept
      : connector_(&connector), timers_(&timers), pool_(&pool), cfg_(cfg) {}
  basic_fetcher(const basic_fetcher&) = delete;

  [[nodiscard]] const fetch_stats& stats() const noexcept { return stats_; }

  // GET `target` (origin-form: "/path?query") from `host` (a host name, NUL-terminated,
  // also sent as the Host field, with `port` when it is not 80). The Date field and body
  // are copied into `into` (the request's arena), which must outlive their use. `stop`
  // ends the get at any point: the connection is closed and the get ends canceled.
  // Throws: what the connector throws (none of this tree's; `std::bad_alloc` for a frame).
  vtr::task<fetched> get(const char* host, std::uint16_t port, std::string_view target,
                         alloc::arena_ref into, io::cancel_token stop) {
    ++stats_.gets;
    fetched out = co_await exchange(host, port, target, into, stop);
    ++(out.status == fetch_status::ok ? stats_.ok : stats_.failed);
    co_return out;
  }

private:
  // Closes the stream when the caller's stop is requested, so a pending read or write
  // ends at once (the client's own deadlines take no token).
  struct closer : io::cancel_registration {
    stream_type* stream = nullptr;
    static void fire(io::cancel_registration* self) noexcept {
      static_cast<closer*>(self)->stream->close();
    }
  };

  static fetch_status from_connect(dns::connect_status s) noexcept {
    switch (s) {
    case dns::connect_status::connected:
      break;
    case dns::connect_status::name_not_found:
      return fetch_status::name_not_found;
    case dns::connect_status::resolver_timeout:
      return fetch_status::resolver_timeout;
    case dns::connect_status::resolver_failure:
      return fetch_status::resolver_failure;
    case dns::connect_status::connect_failed:
      return fetch_status::connect_failed;
    case dns::connect_status::canceled:
      return fetch_status::canceled;
    }
    return fetch_status::ok;
  }

  // The Host field: `host`, or `host:port`, in `into`. Empty when it does not fit.
  static std::string_view host_field(const char* host, std::uint16_t port,
                                     alloc::arena_ref into) noexcept {
    const std::string_view name(host);
    if (port == 80)
      return name;
    char digits[5];
    std::size_t n = 0;
    for (unsigned v = port; v != 0; v /= 10)
      digits[n++] = static_cast<char>('0' + v % 10);
    char* text = static_cast<char*>(into.allocate(name.size() + 1 + n, 1));
    if (text == nullptr)
      return {};
    std::memcpy(text, name.data(), name.size());
    text[name.size()] = ':';
    for (std::size_t i = 0; i < n; ++i)
      text[name.size() + 1 + i] = digits[n - 1 - i];
    return {text, name.size() + 1 + n};
  }

  // What a failed client step means: the caller's stop, a deadline, or the response.
  fetch_status failed(io::cancel_token stop, std::uint64_t timeouts_before) const noexcept {
    if (stop.requested())
      return fetch_status::canceled;
    return stats_.client.timeouts > timeouts_before ? fetch_status::timed_out
                                                    : fetch_status::bad_response;
  }

  vtr::task<fetched> exchange(const char* host, std::uint16_t port, std::string_view target,
                              alloc::arena_ref into, io::cancel_token stop) {
    fetched out;
    if (!cfg_.valid()) {
      out.status = fetch_status::no_resources;
      co_return out;
    }
    auto conn = co_await connector_->connect(host, port, stop);
    if (conn.status != dns::connect_status::connected) {
      out.status = from_connect(conn.status);
      co_return out;
    }
    stream_type& stream = *conn.stream;
    closer on_stop;
    on_stop.stream = &stream;
    if (!stop.register_callback(on_stop, &closer::fire) && stop.requested()) {
      stream.close();
      out.status = fetch_status::canceled;
      co_return out;
    }
    out = co_await request(stream, host, port, target, into, stop);
    stream.close();
    co_return out;
  }

  vtr::task<fetched> request(stream_type& stream, const char* host, std::uint16_t port,
                             std::string_view target, alloc::arena_ref into,
                             io::cancel_token stop) {
    fetched out;
    const std::uint64_t timeouts_before = stats_.client.timeouts;
    const std::string_view host_name = host_field(host, port, into);
    http::client<stream_type, Timers> c(stream, *timers_, *pool_, cfg_.client, stats_.client);
    if (host_name.empty() || !c.begin("GET", target, host_name)) {
      // A target or name the client refuses, or no buffer for the request.
      out.status = host_name.empty() ? fetch_status::too_large : fetch_status::no_resources;
      co_return out;
    }
    if (!co_await c.finish()) {
      out.status = failed(stop, timeouts_before);
      co_return out;
    }
    const auto head = co_await c.receive(into);
    if (!head) {
      out.status = failed(stop, timeouts_before);
      co_return out;
    }
    const http::response_head& h = **head;
    if (h.body == http::response_framing::length && h.content_length > cfg_.max_body) {
      out.status = fetch_status::too_large;
      co_return out;
    }
    char* body = static_cast<char*>(into.allocate(cfg_.max_body, 1));
    if (body == nullptr) {
      out.status = fetch_status::too_large;
      co_return out;
    }
    std::size_t size = 0;
    for (;;) {
      const auto piece = co_await c.read();
      if (!piece) {
        out.status = failed(stop, timeouts_before);
        co_return out;
      }
      if (piece->empty())
        break;
      if (piece->size() > cfg_.max_body - size) {
        out.status = fetch_status::too_large;
        co_return out;
      }
      std::memcpy(body + size, piece->data(), piece->size());
      size += piece->size();
    }
    out.status = fetch_status::ok;
    out.code = h.status;
    out.date = h.find("Date");
    out.body = {body, size};
    co_return out;
  }

  Connector* connector_;
  Timers* timers_;
  buffer_pool* pool_;
  fetch_config cfg_;
  fetch_stats stats_{};
};

} // namespace vtr::web
