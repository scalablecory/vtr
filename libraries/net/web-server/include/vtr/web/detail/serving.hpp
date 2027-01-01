// What a web::serve holds for all its connections, and what it knows of each: the parts that
// depend on no network and no table (vtr/web/serve.hpp).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/serve_error.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// Refused connections that may take their time to read why, each with a frame of its own; one
// beyond them is closed at once.
inline constexpr unsigned most_refusing = 16;

// A line for people, cut where it is too long. What would move a terminal's cursor, or obey
// somebody else, is a space in it: a line repeats what clients sent.
class line {
public:
  static constexpr std::size_t most = 240; // characters
  line& operator<<(std::string_view text) noexcept;
  line& operator<<(std::uint64_t number) noexcept;
  [[nodiscard]] std::string_view view() const noexcept { return {text_, size_}; }

private:
  char text_[most];
  std::size_t size_ = 0;
};

// Why a request is not given to its handler; null when it is.
struct refusal {
  std::uint16_t status;
  std::string_view text; // at most line::most; may change when the caller suspends
  std::string_view type = "text/plain; charset=utf-8";
};
// Over web::limits::requests, on one core and on all (detail/many_cores.hpp).
inline constexpr std::string_view too_many_requests = "Too many requests at the same time.\n";

// What web::found_as adds to a server for everybody: it looks at the hosts that are neither an
// address nor named in web::called. Its own part is behind it (foreign_names).
struct host_check {
  // Null for a host that is a name of this network.
  const refusal* (*refuses)(host_check& self, std::string_view host) noexcept;
};

// One server. It outlives its connections.
struct serving {
  // Throws: invalid_argument (bad_limits, bad_times).
  serving(const web::limits& most, const web::times& waits, alloc::arena_memory* arenas);

  http::server_config config;
  http::server_stats stats;
  paged_buffer_pool<> requests; // what a connection reads into
  paged_buffer_pool<> answers;
  alloc::arena_memory own_arenas{};
  alloc::arena_memory* arenas; // the program's, or own_arenas

  unsigned most_connections, most_requests;
  time::duration last_answers, quiet; // web::times'
  // web::called's, and detail::is_among for them; null when there are none.
  std::span<const std::string_view> names;
  bool (*is_among)(std::span<const std::string_view> names,
                   std::string_view host) noexcept = nullptr;
  bool for_everybody = false;  // no name is refused, but by `hosts`
  host_check* hosts = nullptr; // null without web::found_as

  unsigned connections = 0; // open now
  unsigned running = 0;     // requests that are with a handler, or whose answer is on its way
  unsigned streaming = 0;   // those among them that send a stream, which the end cuts off
  unsigned begun = 0;       // `running`, and those of which a part has come
  unsigned refusing = 0;    // connections over the limit that are still read

  // Failures get one line each second, so that a client that makes many does not fill a log. Those
  // that come before `quiet_until` are counted, and the last one's line is told then.
  time::instant quiet_until{};
  unsigned untold = 0;
  line last_untold;         // it says how many came before it; to tell when `untold` is not zero
  bool tells_later = false; // a task waits to tell it

  io::cancel_source ending; // requested when nothing more is accepted
  io::cancel_source cut;    // requested when the time for the last answers is over
  io::cancel_source gone;   // requested when the last connection has gone after `ending`
};

// One request, from its first byte until its answer is written, or its place for the next one:
// what of it the server counts. Whoever has it calls answered() at the end.
class asking {
public:
  explicit asking(serving& of) noexcept : all(&of) {}
  asking(const asking&) = delete;
  asking& operator=(const asking&) = delete;

  // Whether this request is served, and counts it then.
  const refusal* admit(const http::request_head& head) noexcept;
  // The same, before it is known how: counts nothing.
  [[nodiscard]] const refusal* refuses(const http::request_head& head) const noexcept;
  // Its handler sends a stream, which has no end of its own.
  void streams() noexcept;
  // A part of a request has come.
  void begins() noexcept;
  void answered() noexcept;

  serving* all;
  bool asked = false; // a request is under way

protected:
  ~asking() = default;
  bool counted_ = false; // in serving::running
  bool streams_ = false; // in serving::streaming
};

// One connection of HTTP/1.1, which has one request at a time. At the server's end one without a
// request is closed, and one with a request answers it first.
class visit : io::cancel_registration, public asking {
public:
  explicit visit(serving& all) noexcept;
  ~visit();

  // As asking::streams: the server's end is the stream's, and so the connection's.
  void streams() noexcept;
  // As asking::answered. After the server's end nothing more is waited for: a read that began
  // beside the handler, and would be the next request's, ends here.
  void answered() noexcept;

  bool closing = false;  // what the client sends from here on is no request (http's `linger`)
  bool cut_idle = false; // the end came while no request was under way
  // Ends the read that is under way; null while there is none (awaited_read).
  io::cancel_source* reading = nullptr;
  // http's stop for the connection: the server's cut, and its end already where nothing waits for
  // an answer (an event stream, a form of the password's page). What the handler still says goes
  // out until the cut (http::server_config::cut).
  io::linked_cancel_source hard;

private:
  static void ends(io::cancel_registration* self) noexcept;
};

// What the handlers of a connection hold for the request that they serve: its `visit`. Where a
// connection has many requests at once, the function that they call names it (`serves`), so that
// the handlers have no parameter for it, and keep their names.
template <class Hears>
struct request_of {
  using type = visit;
};
template <class Hears>
  requires requires { typename Hears::serves; }
struct request_of<Hears> {
  using type = typename Hears::serves;
};

// Such a function, of a lambda.
template <class Lambda>
struct for_each_request : Lambda {
  using serves = asking;
};

// A connection's reads: between two requests the server's end ends them too. A read may begin
// beside a handler and wait on for the next request, so whether one is under way is asked when the
// end comes, and again when the answer has gone (visit::answered). `Make` returns the stream's own
// read with the token that it is given.
template <class Make>
class awaited_read : io::cancel_registration {
  using below = std::invoke_result_t<Make&, io::cancel_token>;

public:
  awaited_read(visit& of, io::cancel_token given, Make make)
      : of_(&of), either_(given), read_(begin(make)) {
    of.reading = &either_.source();
  }
  awaited_read(const awaited_read&) = delete;
  awaited_read& operator=(const awaited_read&) = delete;
  ~awaited_read() { over(); }

  bool await_ready() noexcept { return read_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return read_.await_suspend(waiter);
  }
  auto await_resume() {
    over();
    auto got = read_.await_resume();
    if (got.status && *got.status != 0 && !of_->closing) {
      of_->begins();
      of_->cut_idle = false; // it came first, so it is served
    }
    return got;
  }

private:
  void over() noexcept {
    unregister();
    of_->reading = nullptr;
  }
  below begin(Make& make) {
    if (!of_->all->ending.token().register_callback(*this, &ended) && !of_->asked) {
      // The end has come. Behind an answer the rest of what the client sent is read away
      // (http's `linger`), so that no reset overtakes the answer; else there is nothing to read.
      if (!of_->closing || of_->cut_idle)
        either_.source().request_cancel();
    }
    return make(either_.token());
  }
  static void ended(io::cancel_registration* self) noexcept {
    auto* const read = static_cast<awaited_read*>(self);
    // `asked`: a request is with its handler, and has its answer first.
    if (read->of_->closing || read->of_->asked)
      return;
    read->of_->cut_idle = true;
    read->either_.source().request_cancel();
  }

  visit* of_;
  io::linked_cancel_source either_; // the connection's token, or the server's end
  below read_;
};

// The connection's stream as http takes it (`Below` in the form of io::legacy_stream), with its
// reads watched. What else it can do stays.
template <class Below>
class watched_stream : public Below {
public:
  watched_stream(Below&& stream, visit& of) noexcept : Below(std::move(stream)), of_(&of) {}

  auto read(vtr::lease room, io::cancel_token stop = {}) {
    // http reads on behind what it has: the start of a request that came with the last one.
    if (room.size() != 0 && !of_->closing)
      of_->begins();
    auto make = [this, room = std::move(room)](io::cancel_token either) mutable {
      return this->Below::read(std::move(room), either);
    };
    return awaited_read<decltype(make)>(*of_, stop, std::move(make));
  }
  // http says it when it closes the connection, in good order or with a reset that waits.
  void no_more_requests() noexcept { of_->closing = true; }

private:
  visit* of_;
};

// A name under .local that another machine has gets a number, from 2: the server is lamp-2.local.
// Its certificate is for the numbers to this one, a single digit (local_names,
// vtr/web/found_as.hpp).
inline constexpr unsigned last_certified_number = 9;

// Where a server is, but for the host: what its lines say of the address that a person opens.
struct place_served {
  std::string_view scheme; // "http"
  std::string_view page;   // "/", or the first page (detail/front_page.hpp)
  std::uint16_t port;
};
// "serving on http://127.0.0.1:8080/porch", and where others may come too "and for other
// machines", with "at http://192.0.2.7:8080/porch" when it is known that they reach it at `own`.
line serving_line(const place_served& at, const io::ipv6_address& host, bool for_others_too,
                  std::optional<io::ipv6_address> own = {}) noexcept;
// "http://192.0.2.7:8080/porch"
void add_address(line& out, const place_served& at, const io::ipv6_address& host) noexcept;
// "GET /porch failed: the lamp does not answer", with "(and 3 more before)" where `untold` is 3.
// Of the target only the path, for a query may hold what is nobody's business, and at most
// `most_of_a_path` of it, so that the reason has room.
inline constexpr std::size_t most_of_a_path = 80;
line failure_line(std::string_view method, std::string_view target, const std::exception* thrown,
                  unsigned untold) noexcept;
// "ending: 2 requests still get their answer, and 1 is still being sent", of which one part may be
// missing, and after a Ctrl-C "(Ctrl-C again ends at once)"
line ending_line(unsigned running, unsigned arriving, bool by_key) noexcept;
// "still waiting: 1 handler goes on after its request was stopped"
line waiting_line(unsigned running) noexcept;
// "no more connections get in for now, with 1019 open: this program may have 1024 files ...".
// `reason` is the network's.
line full_line(unsigned open, std::string_view reason) noexcept;

// What a listener refused, as serve_error where that says more.
std::optional<serve_error> why_no_listener(const failure& below, std::uint16_t port) noexcept;
// "port 8080 is in use: by another program, or this one runs already", for the person at the
// console; what the exception then says is the same for every port.
line no_port_line(serve_error why, std::uint16_t port) noexcept;
// "192.0.2.7 is no address of this machine".
line no_address_line(const io::ipv6_address& host) noexcept;

} // namespace vtr::web::detail
