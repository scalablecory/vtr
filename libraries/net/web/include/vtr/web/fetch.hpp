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
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/http/client.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/cause.hpp>

namespace vtr::web {

// How a get ended. The host's event log names them by value, in this order
// (platforms/web-host/common/include/vtr/web_host/reports.hpp's describe_fetch): change
// both.
enum class fetch_status : std::uint8_t {
  ok,               // a response, whatever its status (`fetched::code`), its body whole
  name_not_found,   // the name does not exist or has no address
  resolver_timeout, // no DNS server answered in time
  resolver_failure, // the DNS servers failed, or none is known yet
  connect_failed,   // every address refused or did not answer in time
  bad_response,     // not HTTP, closed or reset early, or a head the arena cannot hold
  too_large,        // a body over fetch_config::max_body, or no arena room for it
  timed_out,        // the request or response took longer than the client's timeouts
  no_resources,     // no buffer in the pool for the request or the response
  canceled,         // the caller's stop
  // A request the client cannot send: a target or host it refuses (a byte a request line
  // or field cannot carry, a head over client.max_request_head), or a fetch_config that is
  // not valid. Nothing was sent (the name may have been resolved and connected to).
  invalid_request,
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
  http::client_stats client{}; // every get's client, summed as each get ends
};

// A get's operation in the host's event log (decision 0244), as the fetcher's hook carries
// it from the get's start to its end: the host's values (log::op_parts), opaque here.
struct fetch_trace {
  std::uint32_t id = 0, parent = 0;
  std::int64_t started_ns = 0;
};

// What a get reports on the way (fetch_hook::stepped).
enum class fetch_step : std::uint8_t {
  connected, // the name resolved and a connection made: the request goes next
};

// Where a fetcher reports each get (report_to): a context and function pointers, each
// tested before its call, so the type of web::fetcher does not depend on the host's event
// log. `started` at the get's start, with the cause the handler gave (cause.hpp), the host,
// port and target; `stepped` at each fetch_step; `ended` once, with what the get gave, or
// null when it ended by a throw or by its frame's destruction; `connect_waiting` when a
// connect attempt waits for the SYN-ACK, with its retransmission deadline (`until`, on the
// timers' clock), where the connector offers connect_watched and its streams a watched
// connect (dns::connector over netstack's: decision 0244 amendment A4). All noexcept, on
// the get's core. A fetcher with this hook that was never given one pays a test of
// `started` per get.
struct fetch_hook {
  void* context = nullptr;
  fetch_trace (*started)(void* context, cause parent, const char* host, std::uint16_t port,
                         std::string_view target) noexcept = nullptr;
  void (*stepped)(void* context, fetch_trace& trace, fetch_step step) noexcept = nullptr;
  void (*ended)(void* context, fetch_trace& trace, const fetched* got) noexcept = nullptr;
  void (*connect_waiting)(void* context, fetch_trace& trace,
                          time::instant until) noexcept = nullptr;
};

// A fetcher that reports nothing (basic_fetcher's default): no hook in the object, no test
// in a get.
struct no_fetch_hook {};

// Gets over `Connector` (dns::connector over a host's resolver and stream source) with
// `Timers`; each get's two buffers (request and response) come from `pool`, whose
// buffers must hold a response head and fetch_config's request head. The connector,
// timers and pool must outlive the fetcher; one fetcher serves any number of concurrent
// gets on its core. `Hook`: fetch_hook to report each get (report_to), or no_fetch_hook,
// which costs nothing (a host's web::fetcher, whose type its handlers name before the
// host's options are seen, takes fetch_hook).
template <class Connector, io::timer_service Timers, class Hook = no_fetch_hook>
class basic_fetcher {
  static_assert(std::is_same_v<Hook, fetch_hook> || std::is_same_v<Hook, no_fetch_hook>,
                "a fetcher's hook is web::fetch_hook or web::no_fetch_hook");
  static constexpr bool reports = std::is_same_v<Hook, fetch_hook>;

public:
  using stream_type = typename Connector::stream_type;

  basic_fetcher(Connector& connector, Timers& timers, buffer_pool& pool,
                const fetch_config& cfg = {}) noexcept
      : connector_(&connector), timers_(&timers), pool_(&pool), cfg_(cfg) {}
  basic_fetcher(const basic_fetcher&) = delete;

  [[nodiscard]] const fetch_stats& stats() const noexcept { return stats_; }

  // Where each get is reported from now on (fetch_hook; the host, once its event log is
  // built). Its context must outlive every get.
  void report_to(const fetch_hook& hook) noexcept
    requires reports
  {
    hook_ = hook;
  }

  // GET `target` (origin-form: "/path?query") from `host` (a host name, NUL-terminated,
  // also sent as the Host field, with `port` when it is not 80). The Date field and body
  // are copied into `into` (the request's arena), which must outlive their use. `stop`
  // ends the get at any point: the connection is closed and the get ends canceled.
  // `parent`: the operation the get is done for (a handler's web::cause), for the report.
  // Throws: what the connector throws (none of this tree's; `std::bad_alloc` for a frame).
  vtr::task<fetched> get(const char* host, std::uint16_t port, std::string_view target,
                         alloc::arena& into, io::cancel_token stop, cause parent = {}) {
    ++stats_.gets;
    if constexpr (reports) {
      traced trace(&hook_);
      if (hook_.started != nullptr)
        trace.trace = hook_.started(hook_.context, parent, host, port, target);
      fetched out = co_await exchange(host, port, target, into, stop, trace);
      ++(out.status == fetch_status::ok ? stats_.ok : stats_.failed);
      trace.end(&out);
      co_return out;
    } else {
      (void)parent;
      untraced trace;
      fetched out = co_await exchange(host, port, target, into, stop, trace);
      ++(out.status == fetch_status::ok ? stats_.ok : stats_.failed);
      co_return out;
    }
  }

private:
  // A get of a fetcher without a hook: nothing to report.
  struct untraced {
    void step(fetch_step) noexcept {}
  };
  // A get's report (fetch_hook): ended once, by end() or, after a throw or the frame's
  // destruction, by the destructor with nothing.
  struct traced {
    const fetch_hook* hook; // the fetcher's
    fetch_trace trace{};    // what the hook's started gave
    bool ended = false;     // set by end
    explicit traced(const fetch_hook* h) noexcept : hook(h) {}
    traced(const traced&) = delete;
    traced& operator=(const traced&) = delete;
    ~traced() { end(nullptr); }
    void step(fetch_step s) noexcept {
      if (hook->stepped != nullptr)
        hook->stepped(hook->context, trace, s);
    }
    void end(const fetched* got) noexcept {
      if (!ended && hook->ended != nullptr)
        hook->ended(hook->context, trace, got);
      ended = true;
    }
    // The watch a watched connect is given (net::tcp_watch: `Wait` is net::tcp_wait, a
    // template so this header does not include netstack's).
    template <class Wait>
    void waiting(const Wait& wait) noexcept {
      if (hook->connect_waiting != nullptr)
        hook->connect_waiting(hook->context, trace, wait.until);
    }
    void waited() noexcept {}
  };
  using trace_type = std::conditional_t<reports, traced, untraced>;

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
    case dns::connect_status::local_name:
      return fetch_status::name_not_found;
    case dns::connect_status::resolver_timeout:
      return fetch_status::resolver_timeout;
    case dns::connect_status::resolver_failure:
    case dns::connect_status::no_resources:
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
                                     alloc::arena& into) noexcept {
    const std::string_view name(host);
    if (port == 80)
      return name;
    char digits[charconv::max_integer_chars<std::uint16_t>];
    const std::size_t n = charconv::format_integer(port, digits);
    char* text = static_cast<char*>(into.allocate(name.size() + 1 + n, 1));
    if (text == nullptr)
      return {};
    std::memcpy(text, name.data(), name.size());
    text[name.size()] = ':';
    std::memcpy(text + name.size() + 1, digits, n);
    return {text, name.size() + 1 + n};
  }

  // What a failed client step of one get means: the caller's stop, a deadline of that
  // get's client (`mine`: its own counters, not the fetcher's sum, which other gets
  // change meanwhile), no buffer, or the response.
  static fetch_status failed(io::cancel_token stop, const http::client_stats& mine,
                             bool no_buffer = false) noexcept {
    if (stop.requested())
      return fetch_status::canceled;
    if (mine.timeouts != 0)
      return fetch_status::timed_out;
    return no_buffer ? fetch_status::no_resources : fetch_status::bad_response;
  }

  // One get's client counters, added to the fetcher's when the get ends, however it ends.
  struct get_stats {
    http::client_stats mine{};
    http::client_stats* sum;
    explicit get_stats(http::client_stats& total) noexcept : sum(&total) {}
    get_stats(const get_stats&) = delete;
    ~get_stats() {
      sum->requests += mine.requests;
      sum->responses += mine.responses;
      sum->interim += mine.interim;
      sum->bad_responses += mine.bad_responses;
      sum->timeouts += mine.timeouts;
    }
  };

  // The connector's connect for a get: a reported get's operation is its context, when the
  // connector takes one (dns::connector passes it to its lookups); else none is given. A
  // reported get is also the watch of a connector that takes one (connect_watched), which
  // must outlive the connect: the get's frame holds it.
  template <class Trace>
  auto connect_for(const char* host, std::uint16_t port, io::cancel_token stop, Trace& trace) {
    if constexpr (reports && requires {
                    connector_->connect_watched(host, port, stop, trace, cause{trace.trace.id});
                  })
      return connector_->connect_watched(host, port, stop, trace, cause{trace.trace.id});
    else if constexpr (requires { connector_->connect(host, port, stop, cause{trace.trace.id}); })
      return connector_->connect(host, port, stop, cause{trace.trace.id});
    else
      return connector_->connect(host, port, stop);
  }

  vtr::task<fetched> exchange(const char* host, std::uint16_t port, std::string_view target,
                              alloc::arena& into, io::cancel_token stop, trace_type& trace) {
    fetched out;
    if (!cfg_.valid()) {
      out.status = fetch_status::invalid_request;
      co_return out;
    }
    // A reported get gives its connect the get's operation, which the connector passes to
    // its lookups (dns::connector's context): the lookups' parent.
    auto conn = co_await connect_for(host, port, stop, trace);
    if (conn.status != dns::connect_status::connected) {
      out.status = from_connect(conn.status);
      co_return out;
    }
    trace.step(fetch_step::connected);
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
                             std::string_view target, alloc::arena& into, io::cancel_token stop) {
    fetched out;
    get_stats counted(stats_.client);
    const std::string_view host_name = host_field(host, port, into);
    http::client<stream_type, Timers> c(stream, *timers_, *pool_, cfg_.client, counted.mine);
    if (host_name.empty() || !c.begin("GET", target, host_name)) {
      // No arena room for the Host field, or a target or name the client refuses.
      out.status = host_name.empty() ? fetch_status::too_large : fetch_status::invalid_request;
      co_return out;
    }
    // finish() takes the request's buffer before it first suspends, so a pool empty now
    // is the reason it fails.
    const bool request_buffer = pool_->available() != 0;
    if (!co_await c.finish()) {
      out.status = failed(stop, counted.mine, !request_buffer);
      co_return out;
    }
    const auto head = co_await c.receive(into);
    if (!head) {
      out.status = failed(stop, counted.mine, head.error() == io::error::no_buffer_space);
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
        out.status = failed(stop, counted.mine);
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
  // With fetch_hook: set by report_to; unset, nothing is reported. No field otherwise.
  [[no_unique_address]] Hook hook_{};
};

} // namespace vtr::web
