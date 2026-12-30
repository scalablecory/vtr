// The server behind web::serve (vtr/web/serve.hpp, which includes this): its listener, what it
// does with each connection, and its end.
#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/together.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/detail/watched.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// The time of day for the Date field (RFC 9110 6.6.1), from a network that knows it.
template <class Network>
struct date_from {
  Network* net;
  [[nodiscard]] std::int64_t unix_time() const noexcept {
    return static_cast<std::int64_t>(net->wall_clock().unix_ms() / 1000);
  }
};
template <class Network>
concept knows_time = requires(Network& net) {
  { net.wall_clock().unix_ms() } -> std::convertible_to<std::uint64_t>;
};

// Whether an accept can find no room, and the network says why (vtr/net/network.hpp's README).
// One without an operating system has no such failure, and pays nothing here.
template <class Network>
concept explains_full = requires(Network& net, std::span<char> room) {
  { net.why_full(io::error::no_descriptors, room) } -> std::convertible_to<std::string_view>;
};
// Until when nothing more is said of accepts that found no descriptor, and no memory.
struct told_full {
  time::instant quiet[2]{};
};
// The same where that cannot be.
struct never_full {};

// Whether other programs run on this machine, which reach it at a loopback address. A machine
// without an operating system is the program alone, and its network says so with
// `static constexpr bool has_loopback = false`: there a server is for everybody.
template <class Network>
consteval bool has_loopback() noexcept {
  if constexpr (requires { Network::has_loopback; })
    return Network::has_loopback;
  else
    return true;
}
inline constexpr io::ipv6_address loopback =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

// Nobody was named to be told, so the network is, if it has a console.
struct tells_network {};

// A line on one of several cores: to web::tells's function, or to the network's console. One at a
// time, of all servers of the program.
template <class Network, class Told>
void tell_from_core(Network& net, Told& told, std::string_view text) noexcept {
  net.core().in_turn([&] {
    if constexpr (!std::same_as<Told, tells_network>)
      told.hears(text);
    else if constexpr (requires { net.tell(text); })
      net.tell(text);
  });
}

// What the servers of all cores at one port share: also a key and a password, where `Part` has a
// `for_all` for that.
template <class Part>
struct shares_nothing {};
template <class Part>
struct shared_of {
  using type = shares_nothing<Part>;
};
template <class Part>
  requires requires { typename Part::for_all; }
struct shared_of<Part> {
  using type = typename Part::for_all;
};
template <class Secured, class Guard>
struct all_servers : server_of_all {
  using server_of_all::server_of_all;
  [[no_unique_address]] typename shared_of<Secured>::type secured;
  [[no_unique_address]] typename shared_of<Guard>::type guard;
};
// One core's server in them, and what stands in its place in a program on one core.
template <class Secured, class Guard>
struct among_others {
  using shared = all_servers<Secured, Guard>;
  // Throws: invalid_argument (not_alike); out_of_space.
  template <class Listener>
  among_others(Listener& at, teller who, unsigned requests) try
      : all(at), mine(*all, who), most_requests(requests) {
  } catch (const vtr::invalid_argument&) {
    raise<invalid_argument>(cores_error::not_alike);
  }
  net::together<shared> all;
  core_of_server mine;
  unsigned most_requests; // of all cores together
};
struct alone {
  template <class Listener>
  alone(Listener&, teller, unsigned) noexcept {}
};

// The connections as they come, without web::https (whose end is in vtr/web/https.hpp), and
// what stands in the place of that option.
struct not_secured;
struct in_the_clear {
  static constexpr std::string_view scheme = "http";
  explicit in_the_clear(const not_secured&) noexcept {}
};
struct not_secured {
  using secured_by = in_the_clear;
};

// A server without web::found_as (vtr/web/found_as.hpp), and what stands in the place of that
// option.
struct not_named;
struct without_name {
  template <class Network>
  without_name(Network&, const not_named&, const place_served&) noexcept {}
};
struct not_named {
  template <class Network>
  using name_on = without_name;
};

// A server without a password (vtr/web/password.hpp), and what stands in the place of that option.
struct not_guarded;
struct open_to_all {
  explicit open_to_all(const not_guarded&) noexcept {}
};
struct not_guarded {
  using guarded_by = open_to_all;
};

// What web::h3 adds to a server whose connections `Secured` secures: its UDP port, and a handler
// over TCP that tells of it (vtr/web/detail/over_quic.hpp). Without it neither is there.
struct no_quic_port {
  template <class Bind>
  no_quic_port(const web::limits&, std::uint16_t, Bind) noexcept {}
};
template <class Secured>
concept over_quic_too = requires { Secured::speaks_http3; };
template <class Secured, class Network>
struct beside_tcp {
  using port_type = no_quic_port;
  template <class Handler>
  using announced = Handler;
};
template <over_quic_too Secured, class Network>
struct beside_tcp<Secured, Network> {
  using port_type = typename Secured::template port_type<Network>;
  template <class Handler>
  using announced = typename Secured::template announced<Handler>;
};
template <class Server>
struct front_over_quic;
line no_udp_port_line(serve_error why, std::uint16_t port) noexcept;

// Where a server without web::at listens; this stands in the place of that option.
struct usual_place {
  std::uint16_t port;
  bool everybody; // every address of the machine, else the loopback one
};

template <class Network, class Router, class Told, class Secured, class Name = without_name,
          class Guard = open_to_all, class Place = usual_place>
class server {
  static constexpr bool has_address = std::same_as<Place, web::at>;
  using listener_type = io::legacy_listener<typename Network::listener_type>;
  using stream_type = typename listener_type::stream_type;
  static constexpr bool in_secret = !std::derived_from<Secured, in_the_clear>;
  static constexpr bool speaks_http2 = requires { Secured::speaks_http2; }; // web::h2
  static constexpr bool speaks_http3 = over_quic_too<Secured>;              // web::h3
  static constexpr bool has_name = !std::same_as<Name, without_name>;
  static constexpr bool has_password = !std::same_as<Guard, open_to_all>;
  static constexpr bool on_many = has_cores<Network>; // it is a part of one server (`many_`)

public:
  // Listens. `page` is what stands behind the address in the lines, and lives as long as the
  // program. Throws: invalid_argument (bad_limits, bad_times); state_conflict (port_taken,
  // port_refused, no_such_address), after a line that names the port or the address; what the
  // network's listen throws; what net::machine_name's constructor does.
  template <class Security, class Named, class Guarding>
  server(Network& net, Router& router, Told told, const Security& secured, const Named& named,
         Guarding guarding, const Place& place, std::string_view page, const web::limits& most,
         const web::times& waits, alloc::arena_memory* arenas)
      : net_(&net), router_(&router), told_(std::move(told)), secured_(secured),
        all_(with_room(most), waits, arenas), listener_(listen(net, place)),
        at_{.scheme = Secured::scheme, .page = page, .port = listener_->local_endpoint().port()},
        quic_(most, at_.port,
              [&, this] {
                if constexpr (speaks_http3)
                  return bind(net, place);
                else
                  (void)this;
              }),
        many_(*listener_, {this, &hears}, most.requests), name_(net, named, at_), guard_(guarding) {
    all_.for_everybody = lets_in_others(place);
    if constexpr (has_address)
      address_ = place.where.address();
    if constexpr (on_many) {
      all_.most_requests = no_limit; // counted_handler counts those of all
      // With web::h3 there is one core, and those over UDP count too.
      if (!speaks_http3 && most.connections != no_limit && listener_->most(most.connections))
        all_.most_connections = no_limit; // the listener does
      if constexpr (has_name) {
        name_.joins(many_.mine);
        all_.hosts = &name_.hosts(this, [](void* self, std::string_view text) noexcept {
          auto& it = *static_cast<server*>(self);
          if (it.many_.mine.tells_name(it.net_->loop().now(), Name::between_lines_of_names))
            it.tell(text);
        });
      }
    } else if constexpr (has_name)
      all_.hosts = &name_.hosts(this, [](void* self, std::string_view text) noexcept {
        static_cast<server*>(self)->tell(text);
      });
  }
  server(const server&) = delete;
  server& operator=(const server&) = delete;

  [[nodiscard]] serving& all() noexcept { return all_; }
  [[nodiscard]] Router& table() const noexcept { return *router_; }

  // Serves until `stop`, or Ctrl-C where the network hears of it, and to the end of the last
  // connection. Throws: out_of_space when there is not even memory to begin; what the key and
  // its certificate can throw (vtr/web/https.hpp), and the password (vtr/web/password.hpp).
  vtr::task<void> run(io::cancel_token stop) {
    // The port is taken already: who comes now waits for a moment.
    if constexpr (in_secret && on_many) {
      const bool there =
          co_await secured_.begin_on_many(*net_, many_.all->secured, all_.names, stop,
                                          [this](std::string_view text) noexcept { tell(text); });
      if (!there)
        co_return;
    } else if constexpr (in_secret) {
      co_await secured_.begin(*net_, all_.names,
                              [this](std::string_view text) noexcept { tell(text); });
    }
    // The last ones are the names under .local. The certificate is all that they are for: another
    // machine may have such a name, whose pages may change nothing here.
    if constexpr (in_secret && has_name)
      all_.names = all_.names.first(all_.names.size() - Name::certified::count);
    if constexpr (has_password && on_many) {
      const bool there = co_await guard_.begin_on_many(
          *net_, many_.all->guard, at_.port, in_secret, all_.for_everybody, stop,
          [this](std::string_view text) noexcept { tell(text); });
      if (!there)
        co_return;
    } else if constexpr (has_password) {
      co_await guard_.begin(*net_, at_.port, in_secret, all_.for_everybody,
                            [this](std::string_view text) noexcept { tell(text); });
    }
    const auto accepts = [this](exec::open_scope& scope) { return accept_until_stopped(scope); };
    if constexpr (on_many && !requires { net_->ctrl_c(stop); }) {
      stop_with_all either(stop, net_->core().stop());
      co_await exec::with_scope(either.token(), accepts);
    } else {
      co_await exec::with_scope(stop, accepts);
    }
    if (all_.untold != 0) // there was no memory for the task that tells it
      tell(all_.last_untold.view());
    if constexpr (has_password && on_many)
      many_.all->guard.wrong.with(
          [this](auto& it) { it.end([this](std::string_view text) noexcept { tell(text); }); });
    else if constexpr (has_password)
      guard_.end([this](std::string_view text) noexcept { tell(text); });
  }

private:
  template <class Server>
  friend struct front_over_quic;

  decltype(auto) with_room(const web::limits& most) noexcept {
    if constexpr (speaks_http2)
      return secured_.with_room(most);
    else
      return (most);
  }
  static bool lets_in_others(const Place& place) noexcept {
    if constexpr (!has_loopback<Network>())
      return true;
    else if constexpr (has_address)
      return place.for_everybody();
    else
      return place.everybody;
  }
  static io::ipv6_endpoint endpoint_for(const Place& place) noexcept {
    if constexpr (has_address)
      return place.where;
    else
      return {lets_in_others(place) ? io::ipv6_address::any() : loopback, place.port};
  }
  // For the constructor, when `net_` and `told_` are there.
  listener_type listen(Network& net, const Place& place) {
    const io::ipv6_endpoint where = endpoint_for(place);
    try {
      return listener_type(net.listen(where));
    } catch (const failure& below) {
      // Which port it is cannot stand in the exception, whose text is a fixed one.
      if (const auto why = why_no_listener(below, where.port())) {
        tell_no_listener(net, no_port_line(*why, where.port()));
        raise<state_conflict>(*why);
      }
      if constexpr (has_address) {
        if (below.code() == errc::address_unavailable) {
          tell_no_listener(net, no_address_line(where.address()));
          raise<state_conflict>(serve_error::no_such_address);
        }
      }
      throw;
    }
  }
  // For the constructor: the UDP port with the number of the listener's.
  auto bind(Network& net, const Place& place) {
    if constexpr (on_many) {
      if (net.core().count() > 1) {
        if (net.core().tells_mistake())
          hears(this, "web::h3 serves on one core so far, and this program runs on more");
        raise<invalid_argument>(cores_error::h3_on_one_core);
      }
    }
    try {
      return net.bind({endpoint_for(place).address(), at_.port});
    } catch (const failure& below) {
      if (const auto why = why_no_listener(below, at_.port)) {
        tell_no_listener(net, no_udp_port_line(*why, at_.port));
        raise<state_conflict>(*why);
      }
      throw;
    }
  }
  // Also before `many_` is there: which core tries it first says so.
  void tell_no_listener(Network& net, const line& why) noexcept {
    if constexpr (!on_many)
      tell(why.view());
    else if (!net.core().failed_elsewhere())
      hears(this, why.view());
  }
  // "serving on http://127.0.0.1:8080/porch ...", or at the one address that web::at named.
  [[nodiscard]] line where_it_serves() const noexcept {
    if constexpr (has_address)
      if (!address_.is_any())
        return serving_line(at_, address_, false);
    return serving_line(at_, loopback, all_.for_everybody, own_address());
  }
  // Whether that line is known now. A machine without an operating system has its address later,
  // and tell_address() says it.
  [[nodiscard]] bool knows_where() const noexcept {
    if constexpr (has_address)
      return has_loopback<Network>() || !address_.is_any();
    else
      return has_loopback<Network>();
  }
  [[nodiscard]] line where_if_known() const noexcept {
    return knows_where() ? where_it_serves() : line{};
  }

  // Where other machines reach this one, if its network knows.
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept {
    if constexpr (requires { net_->own_address(); })
      return net_->own_address();
    else
      return {};
  }

  // For `many_`, which has one core speak at a time.
  static void hears(void* self, std::string_view text) noexcept {
    if constexpr (on_many)
      tell_from_core(*static_cast<server*>(self)->net_, static_cast<server*>(self)->told_, text);
  }
  void tell(std::string_view text) noexcept {
    if constexpr (on_many)
      many_.mine.tell(text);
    else if constexpr (!std::same_as<Told, tells_network>)
      told_.hears(text);
    else if constexpr (requires { net_->tell(text); })
      net_->tell(text);
  }

  void end_alone() noexcept
    requires(on_many)
  {
    if constexpr (has_name)
      many_.mine.ends_alone(name_.name_here().view());
    else
      many_.mine.ends_alone({});
  }

  vtr::task<void> accept_until_stopped(exec::open_scope& scope) {
    exec::executor& loop = net_->loop();
    // Also when this throws: what was started waits for these, and the scope for it.
    const struct at_the_end {
      serving& all;
      ~at_the_end() {
        all.ending.request_cancel();
        all.cut.request_cancel();
      }
    } ends{all_};
    // What these tasks refer to is the server's and the scope's, for they may outlive this one.
    scope_ = &scope;
    if constexpr (requires(io::cancel_token stop) { net_->ctrl_c(stop); })
      scope.start(watch_ctrl_c(scope, all_.ending.token()));
    // Only now: who reads the line may press Ctrl-C at once.
    if constexpr (on_many) {
      if (many_.mine.ready(where_if_known()))
        scope.start(tell_late(all_.ending.token()));
    } else if constexpr (has_loopback<Network>() || has_address) {
      if (knows_where())
        tell(where_it_serves().view());
    }
    if constexpr (!has_loopback<Network>() && requires { net_->own_address(); })
      if (!knows_where())
        scope.start(tell_address(all_.ending.token()));
    if constexpr (has_name) {
      const auto tells = [this](std::string_view text) noexcept { tell(text); };
      scope.start(name_.run(all_.ending.token(), tells));
      scope.start(name_.tell_changes(all_.ending.token(), tells));
    }
    if constexpr (speaks_http3)
      scope.start(secured_.serve_quic(*this, quic_, *net_, all_,
                                      [this](std::string_view text) noexcept { tell(text); }));
    if constexpr (explains_full<Network>) {
      entrance door{this};
      co_await io::accept_loop(door, loop, admission{this, &scope}, scope.token());
    } else {
      co_await io::accept_loop(*listener_, loop, admission{this, &scope}, scope.token());
    }
    if constexpr (on_many)
      if (!net_->core().stop().requested())
        end_alone();
    // In this order: nobody new, then who waits for nothing, then who has a request open.
    listener_.reset();
    if constexpr (speaks_http3)
      quic_.is_awaited(all_);
    all_.ending.request_cancel();
    const unsigned awaited = all_.running - all_.streaming, arriving = all_.begun - all_.running;
    if constexpr (on_many)
      many_.mine.ending(awaited, arriving, net_->core().stopped_by_key());
    else if (awaited + arriving != 0)
      tell(ending_line(awaited, arriving, by_key_).view());
    if (all_.connections != 0)
      (void)co_await loop.sleep_for(all_.last_answers, all_.gone.token());
    all_.cut.request_cancel();
    if (all_.connections != 0)
      (void)co_await loop.sleep_for(time::seconds(1), all_.gone.token());
    if constexpr (on_many)
      many_.mine.waiting(all_.running);
    else if (all_.running != 0)
      tell(waiting_line(all_.running).view());
  }

  // Once a second has passed: with how many cores it serves, if some are not there yet.
  vtr::task<void> tell_late(io::cancel_token until)
    requires on_many
  {
    (void)co_await net_->loop().sleep_for(time::seconds(1), until);
    if (!until.requested())
      many_.mine.late(where_if_known());
  }

  // Asks the scope to stop, which ends the accept loop alone: the connections have tokens of
  // their own.
  vtr::task<void> watch_ctrl_c(exec::open_scope& scope, io::cancel_token until) {
    by_key_ = co_await net_->ctrl_c(until);
    if (by_key_)
      scope.cancel();
  }

  // A line for a handler that failed, now or when a second has passed since the last one.
  void tell_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    const time::instant now = net_->loop().now();
    if constexpr (on_many) {
      const auto until = many_.mine.failed(head.method, head.target, thrown, now);
      if (!until)
        return;
      try {
        scope_->start(tell_later_for_all(*until));
        return;
      } catch (const vtr::out_of_space&) {
      } catch (const std::bad_alloc&) {
      }
      many_.mine.cannot_wait(); // the next line, or the end, tells it
      return;
    }
    if (now >= all_.quiet_until && !all_.tells_later) {
      all_.quiet_until = now + time::seconds(1);
      tell(failure_line(head.method, head.target, thrown, std::exchange(all_.untold, 0)).view());
      return;
    }
    all_.last_untold = failure_line(head.method, head.target, thrown, all_.untold++);
    if (all_.tells_later)
      return;
    try {
      scope_->start(tell_later());
    } catch (const vtr::out_of_space&) { // the next line, or the end, tells it
    } catch (const std::bad_alloc&) {
    }
  }
  vtr::task<void> tell_later() {
    all_.tells_later = true;
    exec::executor& loop = net_->loop();
    (void)co_await loop.sleep_until(all_.quiet_until, all_.ending.token());
    all_.tells_later = false;
    all_.untold = 0;
    all_.quiet_until = loop.now() + time::seconds(1);
    tell(all_.last_untold.view());
  }
  vtr::task<void> tell_later_for_all(time::instant when)
    requires on_many
  {
    (void)co_await net_->loop().sleep_until(when, all_.ending.token());
    many_.mine.failed_later(net_->loop().now());
  }

  // A machine has its address some time after it has started, and it may get another one: a
  // line for each. It looks once a second. Of several cores one tells it, with how many serve.
  vtr::task<void> tell_address(io::cancel_token until) {
    std::optional<io::ipv6_address> last;
    while (!until.requested()) {
      const std::optional<io::ipv6_address> now = net_->own_address();
      if (now && now != last) {
        const line where = serving_line(at_, *now, false);
        if constexpr (on_many) {
          if (!many_.mine.moved(where)) {
            (void)co_await net_->loop().sleep_for(time::milliseconds(10), until);
            continue;
          }
        } else {
          tell(where.view());
        }
        last = now;
      }
      (void)co_await net_->loop().sleep_for(time::seconds(1), until);
    }
  }

  // A line when the system gives no connection for want of room: who knocks then waits, and
  // learns nothing. One an hour for each reason, for the accept is tried again and again.
  void tell_full(io::error why) noexcept {
    if (why != io::error::no_descriptors && why != io::error::no_buffer_space)
      return;
    if constexpr (on_many) {
      if (!many_.mine.tells_full(why == io::error::no_descriptors, net_->loop().now()))
        return;
      const std::uint64_t open = listener_->open_at_failure().value_or(all_.connections);
      char room[line::most];
      tell(full_line(static_cast<unsigned>(open), net_->why_full(why, room)).view());
      return;
    }
    time::instant& quiet = full_.quiet[why == io::error::no_descriptors ? 0 : 1];
    const time::instant now = net_->loop().now();
    if (now < quiet)
      return;
    quiet = now + time::hours(1);
    char room[line::most];
    tell(full_line(all_.connections, net_->why_full(why, room)).view());
  }

  // The listener as the accept loop has it where the network explains_full: a failure for want
  // of room is told.
  struct entrance {
    using stream_type = server::stream_type;
    using endpoint_type = typename listener_type::endpoint_type;
    class next {
    public:
      next(server* to, io::cancel_token stop) : to_(to), below_(to->listener_->accept(stop)) {}
      bool await_ready() { return below_.await_ready(); }
      template <class Promise>
      auto await_suspend(std::coroutine_handle<Promise> loop) {
        return below_.await_suspend(loop);
      }
      auto await_resume() {
        auto taken = below_.await_resume();
        if (!taken) [[unlikely]]
          to_->tell_full(taken.error());
        return taken;
      }

    private:
      server* to_;
      decltype(std::declval<listener_type&>().accept(io::cancel_token{})) below_;
    };

    server* to;

    next accept(io::cancel_token stop) { return {to, stop}; }
    [[nodiscard]] endpoint_type local_endpoint() const { return to->listener_->local_endpoint(); }
    [[nodiscard]] io::cancel_token descriptor_freed() noexcept
      requires requires(listener_type& below) { below.descriptor_freed(); }
    {
      return to->listener_->descriptor_freed();
    }
  };

  // Which connections are let in (io::accept_policy).
  struct admission {
    server* to;
    exec::open_scope* scope;

    [[nodiscard]] bool valid() const noexcept { return to->all_.config.valid(); }
    io::accept_gate& gate() noexcept { return to->all_.stats.accept_gate; }
    std::uint64_t& accept_errors() noexcept { return to->all_.stats.accept_errors; }
    // None, so that the gate tries again after `backoff` when there is no descriptor. With some
    // it waits until one of them ends, and they may stay for ever: a server in a program with
    // files of its own runs out of descriptors by the program's hand too.
    [[nodiscard]] std::uint64_t active() const noexcept { return 0; }
    [[nodiscard]] time::duration backoff() const noexcept { return to->all_.config.accept_backoff; }
    [[nodiscard]] time::duration reply_timeout() const noexcept {
      return to->all_.config.reject_timeout;
    }

    // A refused frame leaves `accepted` with the loop, which answers that there is no room.
    [[gnu::always_inline]] io::admission admit(stream_type& accepted, io::cancel_token) {
      serving& all = to->all_;
      bool has_room = all.connections < all.most_connections;
      if constexpr (speaks_http3)
        has_room = to->quic_.has_room(all.connections);
      else if constexpr (on_many)
        has_room = has_room && !accepted.one_too_many();
      if (has_room) {
        if (started([&] {
              if constexpr (in_secret)
                return to->serve_one_in_secret(std::move(accepted));
              else if constexpr (speaks_http2)
                return to->serve_one_of_two(std::move(accepted));
              else
                return to->serve_one(std::move(accepted));
            })) {
          if constexpr (speaks_http3)
            to->quic_.make_room(all, to->net_->loop().now(),
                                [this](auto make) { return this->started(make); });
          return {.taken = true, .reply = {}};
        }
        ++all.stats.frame_refusals;
        if constexpr (in_secret)
          return {.taken = false, .reply = {}};
        else
          return {.taken = false, .reply = no_room()};
      }
      ++all.stats.rejected_connections;
      // Its client expects TLS, and a handshake is work: it is closed.
      if constexpr (in_secret)
        return {.taken = false, .reply = {}};
      else
        return refuse_with_a_text(accepted);
    }
    // Where there is a password, nobody has shown it on this connection: who is told so hears
    // nothing of the program.
    vtr::lease no_room() const noexcept {
      if constexpr (has_password)
        return http::busy_reply(to->all_.answers);
      else
        return http::busy_reply(to->all_.answers, *to->router_);
    }
    io::admission refuse_with_a_text(stream_type& accepted) {
      serving& all = to->all_;
      vtr::lease reply = no_room();
      if (!reply.empty() && all.refusing < most_refusing && started([&] {
            return refuse(all, to->net_->loop(), std::move(accepted), std::move(reply));
          }))
        return {.taken = true, .reply = {}};
      return {.taken = false, .reply = std::move(reply)}; // NOLINT(bugprone-use-after-move)
    }

    // Whether there was memory for the task that `make` returns. If not, it has taken nothing.
    template <class Make>
    bool started(Make make) {
      try {
        scope->start(make());
        return true;
      } catch (const vtr::out_of_space&) {
      } catch (const std::bad_alloc&) {
      }
      return false;
    }
  };

  // One connection to its end. `accepted` is the accept loop's, taken before the first wait.
  vtr::task<void> serve_one(stream_type&& accepted) {
    {
      visit of(all_);
      const auto from = visitor_of(accepted);
      watched_stream<stream_type> stream(std::move(accepted), of);
      try {
        if constexpr (on_many)
          co_await answer_on_many(stream, of, from);
        else
          co_await answer(stream, of, from);
      } catch (const vtr::out_of_space&) { // for a frame that the connection needed
        ++all_.stats.frame_refusals;
      } catch (const std::bad_alloc&) {
        ++all_.stats.frame_refusals;
      }
      stream.close();
    }
  }

  // The same for a client that may speak HTTP/2, which its first bytes tell.
  vtr::task<void> serve_one_of_two(stream_type&& accepted) {
    {
      visit of(all_);
      const auto from = visitor_of(accepted);
      stream_type stream(std::move(accepted));
      try {
        auto first = co_await Secured::look_at_first(stream, net_->loop(), all_);
        using begun = typename Secured::template begun<stream_type>;
        if (first.is_http2()) {
          io::no_delay(stream);
          co_await answer_many(begun(std::move(stream), std::move(first.bytes)), from);
        } else if (first.is_http1()) {
          watched_stream<begun> watched(begun(std::move(stream), std::move(first.bytes)), of);
          if constexpr (on_many)
            co_await answer_on_many(watched, of, from);
          else
            co_await answer(watched, of, from);
          watched.close();
        } else {
          stream.close();
        }
      } catch (const vtr::out_of_space&) {
        ++all_.stats.frame_refusals;
      } catch (const std::bad_alloc&) {
        ++all_.stats.frame_refusals;
      }
    }
  }

  // The same over TLS. A client that shakes no hands has the time of a request's head for it.
  vtr::task<void> serve_one_in_secret(stream_type&& accepted) {
    {
      visit of(all_);
      io::no_delay(accepted);
      const auto from = visitor_of(accepted);
      try {
        using below = typename Network::stream_type;
        const auto line = secured_.open(static_cast<below&&>(accepted));
        auto& state = line->state();
        // Made now, while there is nothing to wait for if there is no memory for it.
        vtr::task<void> quiet = state.quiesce();
        try {
          const bool secure = co_await shake_hands(state);
          if constexpr (speaks_http2) {
            if (secure && state.connection().alpn() == "h2")
              co_await answer_many(io::legacy_stream(state.handle()), from);
          }
          if (secure && !(speaks_http2 && state.connection().alpn() == "h2")) {
            using handle = io::legacy_stream<decltype(state.handle())>;
            watched_stream<handle> stream(handle(state.handle()), of);
            if constexpr (on_many)
              co_await answer_on_many(stream, of, from);
            else
              co_await answer(stream, of, from);
            stream.close();
          }
        } catch (const vtr::out_of_space&) {
          ++all_.stats.frame_refusals;
        } catch (const std::bad_alloc&) {
          ++all_.stats.frame_refusals;
        }
        state.close();
        co_await std::move(quiet);
        if (line->no_tls()) {
          vtr::lease told = Secured::told_of_https(all_.answers);
          if (!told.empty() && all_.refusing < most_refusing)
            co_await refuse(all_, net_->loop(), stream_type(std::move(*line->no_tls())),
                            std::move(told));
        }
      } catch (const vtr::out_of_space&) { // for the line itself, or `quiet`
        ++all_.stats.frame_refusals;
      } catch (const std::bad_alloc&) {
        ++all_.stats.frame_refusals;
      }
    }
  }
  // False when it came to nothing: the client went, sent what is no TLS, or was too slow, or
  // the server ends. Throws: out_of_space.
  template <class State>
  vtr::task<bool> shake_hands(State& state) {
    exec::executor& loop = net_->loop();
    io::linked_cancel_source end(all_.ending.token());
    const exec::executor::deadline limit(loop, end.source(), loop.now() + all_.config.head_timeout);
    bool secure = false;
    try {
      secure = co_await state.handshake(end.token());
    } catch (const vtr::out_of_space&) {
      throw;
    } catch (const vtr::failure&) { // the client's, or its connection's
    }
    co_return secure;
  }

  // Who is at the other end, for the line that tells of a wrong password; a server without one asks
  // nobody.
  struct nobody {};
  template <class Connection>
  static auto visitor_of(const Connection& accepted) noexcept {
    if constexpr (!has_password)
      return nobody{};
    else if constexpr (requires { accepted.peer_endpoint().address(); })
      return std::optional<io::ipv6_address>(accepted.peer_endpoint().address());
    else
      return std::optional<io::ipv6_address>();
  }

  // The handler that a connection over TCP is given, around all others: with web::h3 it tells of
  // HTTP/3.
  template <class Handler>
  using outermost = typename beside_tcp<Secured, Network>::template announced<Handler>;
  // `Handler`, which is the outermost one where there is no password.
  template <class Handler, bool = has_password>
  struct if_outermost {
    using type = Handler;
  };
  template <class Handler>
  struct if_outermost<Handler, false> {
    using type = outermost<Handler>;
  };

  template <class Stream, class Visitor>
  vtr::task<void> answer(Stream& stream, visit& of, Visitor from) {
    const auto failed = [this](const http::request_head& head,
                               const std::exception* thrown) noexcept {
      tell_failure(head, thrown);
    };
    using watched = typename if_outermost<watched_handler<Router, decltype(failed)>>::type;
    watched handler(*router_, of, failed);
    if constexpr (has_password) {
      auto wrong = [this, from]() noexcept {
        guard_.wrong_password(from, net_->loop().now(),
                              [this](std::string_view text) noexcept { tell(text); });
      };
      outermost<typename Guard::template handler<watched, decltype(wrong)>> guarded(
          handler, of, guard_.who(), wrong);
      if constexpr (speaks_http3)
        guarded.fields = quic_.always();
      http::connection<Stream, exec::executor, decltype(guarded)> connection(
          stream, net_->loop(), all_.requests, all_.answers, guarded, all_.config, all_.stats,
          vtr::default_frames, *all_.arenas);
      co_await connection.run(of.hard.token());
    } else {
      if constexpr (speaks_http3)
        handler.fields = quic_.always();
      http::connection<Stream, exec::executor, watched> connection(
          stream, net_->loop(), all_.requests, all_.answers, handler, all_.config, all_.stats,
          vtr::default_frames, *all_.arenas);
      co_await connection.run(of.hard.token());
    }
  }

  // The same, with one limit on the requests of all cores and one line for wrong passwords.
  template <class Stream, class Visitor>
  vtr::task<void> answer_on_many(Stream& stream, visit& of, Visitor from) {
    const auto failed = [this](const http::request_head& head,
                               const std::exception* thrown) noexcept {
      tell_failure(head, thrown);
    };
    using watched = watched_handler<Router, decltype(failed)>;
    using counted = typename if_outermost<counted_handler<watched>>::type;
    watched handler(*router_, of, failed);
    counted within(handler, of, *many_.all, many_.most_requests);
    auto wrong = [this, from]() noexcept {
      if constexpr (has_password)
        many_.all->guard.wrong.with([&](auto& it) {
          it.one(from, net_->loop().now(), [this](std::string_view text) noexcept { tell(text); });
        });
      else
        (void)this, (void)from;
    };
    auto&& front = [&]() -> decltype(auto) {
      if constexpr (has_password)
        return outermost<typename Guard::template handler<counted, decltype(wrong)>>(
            within, of, guard_.who(), wrong);
      else
        return (within);
    }();
    if constexpr (speaks_http3)
      front.fields = quic_.always();
    http::connection<Stream, exec::executor, std::remove_cvref_t<decltype(front)>> connection(
        stream, net_->loop(), all_.requests, all_.answers, front, all_.config, all_.stats,
        vtr::default_frames, *all_.arenas);
    co_await connection.run(of.hard.token());
  }

  // One connection of HTTP/2 (web::h2), with many requests at once. Its frame is a block of its
  // own: inlined, all that HTTP/2 holds for a connection would lie in that of one of HTTP/1.1 too.
  template <class Below, class Visitor>
  [[gnu::noinline]] vtr::task<void> answer_many(Below below, Visitor from) {
    if constexpr (speaks_http3) {
      using front_type = decltype(front_for(from));
      typename Secured::template announced_front<front_type> front{front_for(from), quic_.always()};
      co_await secured_.serve_many(std::move(below), net_->loop(), front);
    } else {
      auto front = front_for(from);
      co_await secured_.serve_many(std::move(below), net_->loop(), front);
    }
  }
  // What the handlers of each request on a connection from there are made from, with web::h2 and
  // web::h3.
  template <class Visitor>
  auto front_for(Visitor from) noexcept {
    const for_each_request failed{
        [this](const http::request_head& head, const std::exception* thrown) noexcept {
          tell_failure(head, thrown);
        }};
    const for_each_request wrong{[this, from]() noexcept {
      const auto say = [this](std::string_view text) noexcept { tell(text); };
      if constexpr (has_password && on_many)
        many_.all->guard.wrong.with([&](auto& it) { it.one(from, net_->loop().now(), say); });
      else if constexpr (has_password)
        guard_.wrong_password(from, net_->loop().now(), say);
      else
        (void)this, (void)from, (void)say;
    }};
    typename Secured::template front<Router, decltype(failed), decltype(wrong), Guard, on_many>
        front{.router = router_, .all = &all_, .tell = failed, .wrong = wrong, .guard = &guard_};
    if constexpr (on_many) {
      front.of_all = &*many_.all;
      front.most = many_.most_requests;
    }
    return front;
  }

  // Says that there is no room, and reads on for a moment: a close with a request unread is a
  // reset, which can overtake the answer.
  static vtr::task<void> refuse(serving& all, exec::executor& loop, stream_type&& accepted,
                                vtr::lease&& text) {
    stream_type stream(std::move(accepted));
    vtr::lease reply(std::move(text));
    ++all.refusing;
    {
      io::linked_cancel_source end(all.ending.token());
      const exec::executor::deadline limit(loop, end.source(), loop.now() + all.config.linger);
      auto sent = co_await stream.write(std::move(reply), end.token());
      if (sent.status && stream.shutdown_write()) {
        vtr::lease rest = std::move(sent.buffer);
        while (!rest.empty()) {
          rest.clear();
          auto got = co_await stream.read(std::move(rest), end.token());
          if (!got.status || *got.status == 0)
            break;
          rest = std::move(got.buffer);
        }
      }
      stream.close();
    }
    --all.refusing;
  }

  Network* net_;
  Router* router_;
  [[no_unique_address]] Told told_;
  [[no_unique_address]] Secured secured_;
  serving all_;
  exec::open_scope* scope_ = nullptr;     // of `run`, while there are connections
  bool by_key_ = false;                   // Ctrl-C ended it
  std::optional<listener_type> listener_; // none once nobody new is let in
  place_served at_;                       // for its lines, with its own port
  struct no_address {};
  // web::at's, for the first line.
  [[no_unique_address]] std::conditional_t<has_address, io::ipv6_address, no_address> address_;
  [[no_unique_address]] typename beside_tcp<Secured, Network>::port_type quic_;
  [[no_unique_address]] std::conditional_t<on_many, among_others<Secured, Guard>, alone> many_;
  [[no_unique_address]] Name name_;
  [[no_unique_address]] Guard guard_;
  [[no_unique_address]] std::conditional_t<explains_full<Network>, told_full, never_full> full_;
};

} // namespace vtr::web::detail
