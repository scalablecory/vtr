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
#include <vtr/io/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/connection_memory.hpp>
#include <vtr/quic/endpoint.hpp>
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

// HTTP/3 on one UDP port, from the server's start to its end.
template <class Network>
class quic_port {
public:
  using socket_type = io::legacy_datagram_socket<typename Network::socket_type>;
  // After how long without an answer a client counts as gone: a telephone may be without its
  // network for less.
  static constexpr time::duration gone_after = time::seconds(60);
  // What the system is asked to hold of the datagrams that come while the program is busy.
  static constexpr std::size_t datagrams_held = 4 * 1024 * 1024;

  // `bind` returns the network's socket at `port`, and throws what the server's constructor does.
  template <class Bind>
  quic_port(const web::limits& most, std::uint16_t port, Bind bind)
      : socket_(bind()), most_(most.connections),
        requests_(std::min(most.requests_per_connection, quic_places::most_requests)),
        fields_(announce_h3(port, text_)) {}
  quic_port(const quic_port&) = delete;
  quic_port& operator=(const quic_port&) = delete;

  // The field for the answers over TCP.
  [[nodiscard]] http::prepared_view always() const noexcept { return fields_; }
  // Whether the limit lets one more connection over TCP in, beside `others` there. Those over UDP
  // whose clients have proven nothing do not count, for make_room ends as many as it takes.
  [[nodiscard]] bool has_room(unsigned others) const noexcept {
    const std::size_t proven = places_ == nullptr ? 0 : places_->open() - places_->unproven();
    return most_ == no_limit || std::uint64_t{others} + proven < most_;
  }
  // Once it is in, and `all.connections` counts it. `start` starts a task; without memory for one
  // nobody is told, and the client finds out by its own patience.
  template <class Start>
  void make_room(serving& all, time::instant now, Start start) {
    if (most_ == no_limit || places_ == nullptr)
      return;
    while (std::uint64_t{all.connections} + places_->open() > most_) {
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
    if constexpr (requires(std::span<char> room) {
                    net.hold_datagrams(socket_, datagrams_held, room);
                  }) {
      char room[line::most];
      if (const std::string_view fewer = net.hold_datagrams(socket_, datagrams_held, room);
          !fewer.empty())
        tell(fewer);
    }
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
    quic_places places(tls, shared, all, most_);
    quic::config transport{
        .entropy = random::entropy_ref(net.entropy()), .static_key = key, .cpu = cpu};
    transport.max_streams_bidi = requests_;
    transport.max_streams_uni = quic_places::one_way;
    transport.send_rings = &send_rings;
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
    co_await server.serve(ep, all.ending.token(), all.cut.token());
    if (const std::size_t most = places.short_at(); most != 0 && ep.statistics().refused != 0)
      tell(no_memory_line(most).view());
  }

private:
  static constexpr std::string_view protocols[] = {"h3"};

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
  unsigned requests_;             // at once, of one connection
  quic_places* places_ = nullptr; // while it serves
  bool awaited_ = false;
  std::array<char, announcement_size> text_;
  http::prepared_view fields_; // of text_
};

// The end of the option that secures the connections over TCP (`Secured`, vtr/web/https.hpp),
// also with web::h2, with HTTP/3 beside it.
template <class Secured>
class speaks_quic : public Secured {
  static_assert(!std::derived_from<Secured, in_the_clear>,
                "web::h3: HTTP/3 is always encrypted, and needs a certificate; add web::https{}");

public:
  using Secured::Secured;
  static constexpr bool speaks_http3 = true;
  template <class Network>
  using port_type = quic_port<Network>;
  template <class Handler>
  using announced = announces<Handler>;
  template <class Front>
  using announced_front = front_announces<Front>;
  template <class Router, class Tell, class Wrong, class Guard, bool OnMany>
  using front = http2_front<Router, Tell, Wrong, Guard, OnMany>;

  // Everything over UDP, for `server`. Throws: as quic_port::serve.
  template <class Server, class Network, class Tell>
  vtr::task<void> serve_quic(Server& server, quic_port<Network>& port, Network& net, serving& all,
                             Tell tell) {
    return port.serve(
        net, this->who(), this->chance(), this->processor(), all,
        front_over_quic<Server>{&server,
                                {.head = all.config.head_timeout, .body = all.config.body_timeout}},
        tell);
  }
};

} // namespace vtr::web::detail
