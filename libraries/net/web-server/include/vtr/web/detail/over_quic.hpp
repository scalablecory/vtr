// What a server with web::h3 (vtr/web/h3.hpp) has beside one without: the UDP port, the places of
// its connections with their memory, the handlers of each request there, and the field that tells a
// client over TCP of it.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/whole_datagrams.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/connection_memory.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/larger_datagrams.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/web/detail/many_requests.hpp>
#include <vtr/web/detail/own_identity.hpp>
#include <vtr/web/detail/quic_places.hpp>
#include <vtr/web/detail/server.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/https_error.hpp>
#include <vtr/web/serve_error.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// "Alt-Svc" (RFC 7838 3) with HTTP/3 at `port` for an hour, prepared in `room`, which outlives it.
// An hour, for a browser asks there first for so long, also when the server has gone on without
// web::h3 since.
inline constexpr std::size_t announcement_size = 48;
http::prepared_view announce_h3(std::uint16_t port,
                                std::span<char, announcement_size> room) noexcept;
// "HTTP/3 takes UDP port 8443 beside the one of TCP, and it is in use: ..."
line no_udp_port_line(serve_error why, std::uint16_t port) noexcept;
// "HTTP/3 at port 50000 would have all its clients on one core: ..."
line h3_port_too_high_line(std::uint16_t port) noexcept;
// "HTTP/3 had no memory for more than 812 connections at once, and refused some"
line no_memory_line(std::size_t places) noexcept;
// How large the buffers are in which a handshake sends this chain: a power of two.
std::size_t handshake_buffer(tls::certificate_chain chain) noexcept;

// A handler for HTTP/1.1 with that field on each answer. The server sets `fields`.
template <class Handler>
struct announces : Handler {
  using Handler::Handler;
  http::prepared_view fields;
  [[nodiscard]] http::prepared_view always_fields() const noexcept { return fields; }
};
// The same for an http2_front.
template <class Front>
struct front_announces : Front {
  http::prepared_view fields;
  [[nodiscard]] http::prepared_view always_fields() const noexcept { return fields; }
};

// http3's handler for all connections: a request's handlers are those of a request of HTTP/2,
// over a front of its own, since that knows the client.
template <class Server>
struct front_over_quic {
  template <class Connection>
  using front = decltype(std::declval<Server&>().front_for(
      Server::visitor_of(std::declval<const Connection&>())));
  struct any_connection {
    [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept { return {}; }
  };
  using its_front = front<any_connection>;
  using prepared_heads = typename its_front::prepared_heads;

  struct holds_front {
    its_front of;
  };
  // One for each request (vtr/http3/server.hpp).
  struct for_one : private holds_front, public its_front::handlers {
    template <class Connection>
    for_one(front_over_quic& all, const Connection& from) noexcept
        : holds_front{all.server->front_for(Server::visitor_of(from))},
          its_front::handlers(holds_front::of) {}
  };

  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Server& s) { s.table().unix_time(); }
  {
    return server->table().unix_time();
  }
  // web::times::head and body, and a client that is gone is noticed.
  [[nodiscard]] http3::arrival_limits request_times() const noexcept { return times; }

  Server* server;
  http3::arrival_limits times;
};

// The network's UDP socket, or this core's part of the one that all cores have.
template <class Network>
struct quic_socket {
  static constexpr bool for_all = false;
  using type = typename Network::socket_type;
};
template <class Network>
  requires requires(Network& net, const typename Network::listener_type& at) {
    net.bind_beside(at);
  }
struct quic_socket<Network> {
  static constexpr bool for_all = true;
  using type = decltype(std::declval<Network&>().bind_beside(
      std::declval<const typename Network::listener_type&>()));
};

// The search of each connection for larger datagrams (web::h3).
inline quic::larger_datagrams* make_search(void* at) noexcept {
  return ::new (at) quic::larger_datagrams;
}
inline constexpr quic_places::behind a_search{sizeof(quic::larger_datagrams), &make_search};
static_assert(std::is_trivially_destructible_v<quic::larger_datagrams>); // it goes with its place
static_assert(alignof(quic::larger_datagrams) <= alignof(quic::connection)); // and lies behind it

// HTTP/3 on one UDP port, from the server's start to its end; on several cores a core's part of it.
// `Larger`: each connection asks for larger datagrams, where the socket can keep them whole.
template <class Network, bool Larger>
class quic_port {
public:
  using socket_type = io::legacy_datagram_socket<typename quic_socket<Network>::type>;
  static constexpr bool searches = Larger && io::whole_datagram_socket<socket_type>;
  static constexpr bool for_all = quic_socket<Network>::for_all; // cores share the port
  // After how long without an answer a client counts as gone: a telephone may be without its
  // network for less.
  static constexpr time::duration gone_after = time::seconds(60);
  // What the system is asked to hold of the datagrams that come while the program is busy.
  static constexpr std::size_t datagrams_held = 4 * 1024 * 1024;

  // `bind` returns the network's socket at `port`, and throws what the server's constructor does.
  template <class Bind>
  quic_port(const web::limits& most, std::uint16_t port, Bind bind)
      : socket_(bind()), most_(most.connections),
        requests_(most.requests_per_connection == no_limit ? quic::no_stream_limit
                                                           : most.requests_per_connection),
        fields_(announce_h3(port, text_)) {}
  quic_port(const quic_port&) = delete;
  quic_port& operator=(const quic_port&) = delete;

  // The field for the answers over TCP.
  [[nodiscard]] http::prepared_view always() const noexcept { return fields_; }
  // Before anything else, where cores share the port: this core's part in the server of all.
  void is_part(core_of_server& mine) noexcept
    requires for_all
  {
    mine_ = &mine;
  }
  // Whether the limit lets one more connection over TCP in, beside `others` there. Those over UDP
  // whose clients have proven nothing do not count, for make_room ends as many as it takes. Where
  // cores share the limit it has its place then, until `leaves`.
  [[nodiscard]] bool lets_in(unsigned others) noexcept {
    if (most_ == no_limit)
      return true;
    if constexpr (for_all)
      return mine_->all().takes_connection(most_);
    const std::size_t proven = places_ == nullptr ? 0 : places_->open() - places_->unproven();
    return std::uint64_t{others} + proven < most_;
  }
  void leaves() noexcept
    requires for_all
  {
    if (most_ != no_limit)
      mine_->all().gives_connections(1);
  }
  // Once it is in, and `all.connections` counts it. `start` starts a task; without memory for one
  // nobody is told, and the client finds out by its own patience.
  template <class Start>
  void make_room(serving& all, time::instant now, Start start) {
    if (most_ == no_limit || places_ == nullptr)
      return;
    const auto there = [&]() -> std::uint64_t {
      if constexpr (for_all)
        return std::uint64_t{mine_->all().connections()} + places_->unproven();
      else
        return std::uint64_t{all.connections} + places_->open();
    };
    while (there() > most_) {
      vtr::lease out = all.answers.try_acquire();
      const auto gone =
          places_->drop_unproven(now, out.empty() ? std::span<std::byte>() : out.spare());
      if (gone.conn == nullptr)
        return;
      if (gone.size == 0)
        continue;
      out.commit(static_cast<std::uint32_t>(gone.size));
      (void)start([&] {
        return say_farewell(std::move(out),
                            quic::from_path<typename socket_type::endpoint_type>(gone.to),
                            all.cut.token());
      });
    }
  }
  // At the server's end, before serving::ending: until it has ended, it is one more of the
  // connections for which the end waits.
  void is_awaited(serving& all) noexcept {
    if (places_ == nullptr)
      return;
    awaited_ = true;
    ++all.connections;
  }

  // Serves until serving::ending, and to the last answer or serving::cut. `who` is an own_identity
  // or a given_identity, `chance` the server's random numbers. Throws: out_of_space, io_failure
  // (https_error::no_random_numbers).
  template <class Identity, class Handler, class Tell>
  vtr::task<void> serve(Network& net, const Identity& who, crypto::hmac_drbg& chance,
                        crypto::cpu_features cpu, serving& all, Handler handler, Tell tell) {
    hold_a_crowd(net, tell);
    std::array<std::byte, 32> key;
    if (!random::entropy_ref(net.entropy()).fill(key))
      raise<io_failure>(https_error::no_random_numbers);

    no_time clock;
    const quic_places::session::config tls{.random = chance,
                                           .clock = tls::clock_ref(clock),
                                           .certificates = who.chain(),
                                           .key = who.key(),
                                           .alpn = protocols,
                                           .cpu = cpu};
    paged_buffer_pool<> datagrams(2048), rings(8192), send_rings(32768),
        handshakes(
            static_cast<std::uint32_t>(quic::handshake_memory(handshake_buffer(who.chain()))));
    quic::connection_pools shared(rings, handshakes);
    const quic_places::behind* larger = nullptr;
    if constexpr (searches)
      if (socket_.never_fragment()) // in fragments a probe would arrive, and prove nothing
        larger = &a_search;
    quic_places places(tls, shared, all, most_, of_all(), larger);
    quic::config transport{
        .entropy = random::entropy_ref(net.entropy()), .static_key = key, .cpu = cpu};
    transport.max_streams_bidi = requests_;
    transport.max_streams_uni = quic_places::one_way;
    transport.send_rings = &send_rings;
    // The system would give a client that comes from another address to a core that does not know
    // it. So clients are asked to stay, and one that moves is not heard, on this core either: it
    // connects again.
    if constexpr (for_all)
      transport.disable_active_migration = net.core().count() > 1;
    transport.handshake_timeout = all.config.head_timeout;
    // For who is gone without a word. While there is a request http3 asks the client three times in
    // this period, and one without requests has less than it: web::times::silence, twice.
    transport.idle_timeout = std::max(gone_after, all.config.idle_timeout * 2);
    quic::endpoint ep({.connection = transport, .tls = places.factory()}, places.slots());
    places.serves(ep);
    const is_open here{this, &places, &all};

    const http3::server_config config = config_of(all);
    http3::server_stats stats;
    quic::driver_stats driven;
    http3::server<socket_type, exec::executor, Handler> server(
        socket_, net.loop(), datagrams, all.answers, handler, *all.arenas, config, stats, driven);
    if constexpr (for_all)
      co_await server.serve(ep, all.ending.token(), all.cut.token(), places);
    else
      co_await server.serve(ep, all.ending.token(), all.cut.token());
    if (const std::size_t most = places.short_at(); most != 0 && ep.statistics().refused != 0)
      tell(no_memory_line(most).view());
  }
  // The same on several cores, whose clients the system divides anew when one of the cores' sockets
  // comes or goes: it begins when all have theirs, and keeps its own until all have ended. A core
  // that does not come, or goes on when others end, is not waited for long.
  template <class Identity, class Handler, class Tell>
  vtr::task<void> serve_with_others(Network& net, const Identity& who, crypto::hmac_drbg& chance,
                                    crypto::cpu_features cpu, serving& all, Handler handler,
                                    Tell tell)
    requires for_all
  {
    exec::executor& loop = net.loop();
    const server_of_all& others = mine_->all();
    {
      const server_of_all::over_quic here(mine_->all());
      const time::instant enough = loop.now() + for_who_starts;
      while (!others.all_over_quic() && !all.ending.requested() && loop.now() < enough)
        (void)co_await loop.sleep_for(time::milliseconds(1), all.ending.token());
      // Also the last one here: another may have opened its socket after this one did.
      if (others.cores_over_quic() > 1)
        co_await forget_early_ones(loop, all);
      co_await serve(net, who, chance, cpu, all, handler, tell);
    }
    const time::instant now = loop.now(), alone = now + for_who_ends,
                        enough = now + all.last_answers + time::seconds(1);
    while (!others.none_over_quic() && loop.now() < (others.all_end() ? enough : alone))
      (void)co_await loop.sleep_for(time::milliseconds(1));
  }

private:
  static constexpr std::string_view protocols[] = {"h3"};
  // How long the cores wait for one whose server is not there yet, and for one that has not begun
  // to end.
  static constexpr time::duration for_who_starts = time::seconds(1),
                                  for_who_ends = time::milliseconds(100);

  [[nodiscard]] server_of_all* of_all() const noexcept {
    if constexpr (for_all)
      return &mine_->all();
    else
      return nullptr;
  }

  // Has the socket hold `datagrams_held`, and tells the person when it holds fewer: a new socket
  // has room for a few, and all clients share this one. Each core's own socket is asked itself, any
  // other by its network. One that has no such call does not compile, since nothing else would say
  // why the clients of a crowd find nobody.
  template <class Tell>
  void hold_a_crowd(Network& net, Tell& tell) {
    std::array<char, line::most> room;
    std::string_view fewer;
    if constexpr (requires { socket_.hold_datagrams(datagrams_held, room); }) {
      fewer = socket_.hold_datagrams(datagrams_held, room);
    } else {
      static_assert(
          requires { net.hold_datagrams(socket_, datagrams_held, room); },
          "web::h3: this network has no hold_datagrams(socket, bytes, room) "
          "(vtr/net/network.hpp), so its socket would lose most clients of a crowd; a "
          "class around a network passes the call on");
      fewer = net.hold_datagrams(socket_, datagrams_held, room);
    }
    if (!fewer.empty())
      tell(fewer);
  }

  // While there is an endpoint, and after it for who waits at the end.
  struct is_open {
    quic_port* port;
    serving* all;
    is_open(quic_port* of, quic_places* places, serving* in) noexcept : port(of), all(in) {
      port->places_ = places;
    }
    is_open(const is_open&) = delete;
    is_open& operator=(const is_open&) = delete;
    ~is_open() {
      port->places_ = nullptr;
      if (std::exchange(port->awaited_, false) && --all->connections == 0)
        all->gone.request_cancel();
    }
  };

  // Drops what came here before the last core had its socket: who sent it may be another core's by
  // now, and with an answer from here too its handshake would fail. It sends again. Newer ones that
  // go with them do too.
  vtr::task<void> forget_early_ones(exec::executor& loop, serving& all) {
    const time::instant enough = loop.now() + time::milliseconds(20);
    while (loop.now() < enough) {
      vtr::lease room = all.answers.try_acquire();
      if (room.empty())
        co_return;
      const auto got = co_await io::within(loop, time::milliseconds(1), [&](io::cancel_token stop) {
        return socket_.receive_from(std::move(room), stop);
      });
      if (!got.status)
        co_return;
    }
  }

  // One datagram, whose loss costs its client a wait, as that of any CONNECTION_CLOSE does.
  vtr::task<void> say_farewell(vtr::lease out, typename socket_type::endpoint_type to,
                               io::cancel_token stop) {
    (void)co_await socket_.send_to(std::move(out), to, stop);
  }

  static http3::server_config config_of(const serving& all) noexcept {
    const http::server_config& from = all.config;
    http3::server_config to;
    to.protocol.max_field_section_size = from.limits.max_head;
    to.protocol.max_body = from.limits.max_body;
    to.server_name = from.server_name;
    to.write_timeout = from.write_timeout;
    to.stall_timeout = from.write_timeout;
    to.read_timeout = from.body_timeout;
    to.idle_timeout = from.idle_timeout;
    // Past the time for the last answers, and before the server says that it still waits.
    to.drain_timeout = all.last_answers + time::milliseconds(500);
    return to;
  }

  socket_type socket_;
  unsigned most_;                 // web::limits::connections, with those over TCP
  std::uint64_t requests_;        // at once, of one connection
  quic_places* places_ = nullptr; // while it serves
  bool awaited_ = false;
  struct no_others {};
  [[no_unique_address]] std::conditional_t<for_all, core_of_server*, no_others> mine_{};
  std::array<char, announcement_size> text_;
  http::prepared_view fields_; // of text_
};

// The end of the option that secures the connections over TCP (`Secured`, vtr/web/https.hpp),
// also with web::h2, with HTTP/3 beside it. `Larger`: quic_port's.
template <class Secured, bool Larger>
class speaks_quic : public Secured {
  static_assert(!std::derived_from<Secured, in_the_clear>,
                "web::h3: HTTP/3 is always encrypted, and needs a certificate; add web::https{}");

public:
  using Secured::Secured;
  static constexpr bool speaks_http3 = true;
  template <class Network>
  using port_type = quic_port<Network, Larger>;
  template <class Handler>
  using announced = announces<Handler>;
  template <class Front>
  using announced_front = front_announces<Front>;
  template <class Router, class Tell, class Wrong, class Guard, bool OnMany>
  using front = http2_front<Router, Tell, Wrong, Guard, OnMany>;

  // Everything over UDP, for `server`. Throws: as quic_port::serve.
  template <class Server, class Network, class Tell>
  vtr::task<void> serve_quic(Server& server, port_type<Network>& port, Network& net, serving& all,
                             Tell tell) {
    const front_over_quic<Server> handler{
        &server, {.head = all.config.head_timeout, .body = all.config.body_timeout}};
    if constexpr (port_type<Network>::for_all)
      return port.serve_with_others(net, this->who(), this->chance(), this->processor(), all,
                                    handler, tell);
    else
      return port.serve(net, this->who(), this->chance(), this->processor(), all, handler, tell);
  }
};

} // namespace vtr::web::detail
