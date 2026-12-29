// What a server with web::h2 (vtr/web/h2.hpp) has beside one without: the handlers of each request
// of a connection that has many at once, and the connection's stream, which the server's end cuts.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/server.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// A request among others on its connection, from the end of its head until its answer is written or
// it is given up: what the server counts of it is taken back then.
class one_of_many : public asking {
public:
  explicit one_of_many(serving& of) noexcept : asking(of) { begins(); }
  ~one_of_many() { answered(); }
};

// The handlers of one request, each made over the one below it: a watched_handler, where the
// limits are those of all cores a counted_handler, and behind a password that handler. The last
// is what http2 calls. `Front` is the http2_front that they are made from, and outlives them.
struct its_request {
  one_of_many mine;
  explicit its_request(serving& of) noexcept : mine(of) {}
  [[nodiscard]] one_of_many& request() noexcept { return mine; }
};
template <class Front>
struct watched_one : private its_request, public Front::watched {
  explicit watched_one(Front& of) noexcept
      : its_request(*of.all), Front::watched(*of.router, mine, of.tell) {}
  using its_request::request;
};
template <class Below>
struct made_first {
  Below first;
  [[nodiscard]] one_of_many& request() noexcept { return first.request(); }
};
template <class Front>
struct counted_one : private made_first<watched_one<Front>>, public Front::counted {
  using lower = made_first<watched_one<Front>>;
  explicit counted_one(Front& of) noexcept
      : lower{watched_one<Front>(of)},
        Front::counted(this->first, lower::request(), *of.of_all, of.most) {}
  using lower::request;
};
template <class Front, class Below>
using guarded_by = typename Front::guard_type::template handler<Below, typename Front::wrong_type>;
template <class Front, class Below>
struct guarded_one : private made_first<Below>, public guarded_by<Front, Below> {
  using lower = made_first<Below>;
  explicit guarded_one(Front& of) noexcept
      : lower{Below(of)},
        guarded_by<Front, Below>(this->first, lower::request(), of.guard->who(), of.wrong) {}
};

// http2's handler for one connection: it makes those of each request.
template <class Router, class Tell, class Wrong, class Guard, bool OnMany>
struct http2_front {
  static constexpr bool has_password = !std::same_as<Guard, open_to_all>;
  using watched = watched_handler<Router, Tell>;
  using counted = counted_handler<watched_one<http2_front>>;
  using guard_type = Guard;
  using wrong_type = Wrong;
  using prepared_heads = http::heads_of_t<Router>;

  using unguarded = std::conditional_t<OnMany, counted_one<http2_front>, watched_one<http2_front>>;
  template <bool Guarded, class Below>
  struct last {
    using type = Below;
  };
  template <class Below>
  struct last<true, Below> {
    using type = guarded_one<http2_front, Below>;
  };
  // One for each request (vtr/http2/server.hpp).
  using handlers = typename last<has_password, unguarded>::type;
  struct for_one : handlers {
    explicit for_one(http2_front& of) noexcept : handlers(of) {}
  };

  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Router& r) { r.unix_time(); }
  {
    return router->unix_time();
  }

  Router* router;
  serving* all;
  Tell tell;
  Wrong wrong;
  const Guard* guard;
  server_of_all* of_all = nullptr; // of a program on every core
  unsigned most = no_limit;        // likewise: web::limits::requests
};

// An operation of the connection's stream, which `cut` ends too. It has failed then: http2 takes
// one that was only canceled for a sign to look again. After `cut` none begins: a write whose
// token is requested already may still go through, with the answer that a handler gives when it is
// told to stop. `Make` begins the stream's own operation, with a lease and a token.
template <class Make>
class cut_operation {
  using below = std::invoke_result_t<Make&, vtr::lease, io::cancel_token>;
  using result = decltype(std::declval<below&>().await_resume());

public:
  cut_operation(io::cancel_token cut, io::cancel_token given, vtr::lease bytes, Make make)
      : cut_(cut), given_(given), either_(given), by_cut_(either_.source()) {
    if (cut_.register_callback(by_cut_, &ends_with_it::fire))
      below_.emplace(begun{make, bytes, either_.token()});
    else
      unused_ = std::move(bytes);
  }
  cut_operation(const cut_operation&) = delete;
  cut_operation& operator=(const cut_operation&) = delete;

  bool await_ready() noexcept { return !below_ || below_->await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return below_->await_suspend(waiter);
  }
  result await_resume() {
    if (!below_)
      return {std::unexpected(io::error::connection_reset), std::move(unused_)};
    result got = below_->await_resume();
    if (!got.status && cut_.requested() && !given_.requested())
      got.status = std::unexpected(io::error::connection_reset);
    return got;
  }

private:
  struct ends_with_it : io::cancel_registration {
    explicit ends_with_it(io::cancel_source& source) noexcept : to(&source) {}
    ends_with_it(const ends_with_it&) = delete;
    ends_with_it& operator=(const ends_with_it&) = delete;
    ~ends_with_it() { unregister(); }
    static void fire(io::cancel_registration* self) noexcept {
      static_cast<ends_with_it*>(self)->to->request_cancel();
    }
    io::cancel_source* to;
  };
  // Becomes the operation in its place: it need not move.
  struct begun {
    Make& make;
    vtr::lease& bytes;
    io::cancel_token either;
    operator below() { return make(std::move(bytes), either); }
  };

  io::cancel_token cut_, given_;
  io::linked_cancel_source either_;
  ends_with_it by_cut_;
  std::optional<below> below_; // none when it was cut before it began
  vtr::lease unused_;          // then: the caller's
};

// The stream of a connection of HTTP/2 (`Below` in the form of io::legacy_stream), whose reads and
// writes end when the time for the last answers is over: http2's `cut` asks the handlers alone.
template <class Below>
class cut_stream : public Below {
public:
  cut_stream(Below&& stream, io::cancel_token cut) noexcept : Below(std::move(stream)), cut_(cut) {}

  auto read(vtr::lease room, io::cancel_token stop = {}) {
    return ended_by_cut(stop, std::move(room), [this](vtr::lease it, io::cancel_token either) {
      return this->Below::read(std::move(it), either);
    });
  }
  auto write(vtr::lease bytes, io::cancel_token stop = {},
             io::write_option option = io::write_option::none) {
    return ended_by_cut(stop, std::move(bytes),
                        [this, option](vtr::lease it, io::cancel_token either) {
                          return this->Below::write(std::move(it), either, option);
                        });
  }

private:
  template <class Make>
  cut_operation<Make> ended_by_cut(io::cancel_token given, vtr::lease bytes, Make make) {
    return cut_operation<Make>(cut_, given, std::move(bytes), make);
  }
  io::cancel_token cut_;
};

// What a server with web::h2 has for its connections of HTTP/2. `Secured` is the end of the
// option that secures them (vtr/web/https.hpp), which offers the client both versions.
template <class Secured>
class speaks_many : public Secured {
  static_assert(!std::same_as<Secured, in_the_clear>,
                "web::h2: a client chooses HTTP/2 in the TLS handshake; add web::https{}");

public:
  using Secured::Secured;
  static constexpr bool speaks_http2 = true;
  template <class Router, class Tell, class Wrong, class Guard, bool OnMany>
  using front = http2_front<Router, Tell, Wrong, Guard, OnMany>;

  // web::limits with buffers that hold what http2 writes at once. The server's constructor calls
  // it, before any connection.
  web::limits with_room(web::limits most) noexcept {
    streams_ = most.requests_per_connection;
    constexpr std::uint32_t least = 8192;
    if (most.receive_bytes != 0) // else they are refused
      most.receive_bytes = std::max(most.receive_bytes, least);
    return most;
  }

  template <io::converted_stream Stream>
  auto open(Stream below) {
    return Secured::open(std::move(below), protocols);
  }

  // Serves one connection to its end. Throws: out_of_space, bad_alloc.
  template <class Below, class Front>
  vtr::task<void> serve_many(Below below, exec::executor& loop, Front& handler) {
    serving& all = *handler.all;
    using handle = io::legacy_stream<Below>;
    cut_stream<handle> stream(handle(std::move(below)), all.cut.token());
    const http2::server_config config = config_of(all);
    http2::server_connection<cut_stream<handle>, exec::executor, Front> connection(
        stream, loop, all.requests, all.answers, handler, config, stats_, *all.arenas);
    co_await connection.run(all.ending.token(), all.cut.token());
  }

private:
  static constexpr std::string_view protocols[] = {"h2", "http/1.1"}; // the first is preferred

  http2::server_config config_of(const serving& all) const noexcept {
    const http::server_config& from = all.config;
    http2::server_config to;
    static_assert(web::no_limit == http2::no_limit);
    to.protocol.max_concurrent_streams = streams_;
    // http2 keeps 16 KiB for a request's fields, and no more.
    to.protocol.max_header_list_size =
        static_cast<std::uint32_t>(std::min<std::size_t>(from.limits.max_head, 16384));
    to.limits = from.limits;
    to.idle_timeout = from.idle_timeout;
    to.read_timeout = from.body_timeout;
    to.write_timeout = from.write_timeout;
    to.linger = from.linger;
    to.server_name = from.server_name;
    to.max_request_buffers = ~std::uint32_t{0};
    to.request_timeout = from.head_timeout + from.body_timeout;
    to.window_timeout = from.write_timeout;
    return to;
  }

  http2::server_stats stats_;
  unsigned streams_ = no_limit; // web::limits::requests_per_connection
};

} // namespace vtr::web::detail
