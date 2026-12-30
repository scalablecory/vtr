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
// "HTTP/3 had all the 256 connections that it can have at once, and refused 12"
line no_places_line(std::uint64_t refused, std::size_t places) noexcept;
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

// `count` objects in a block of pages of their own.
template <class T>
class paged_array {
public:
  // Throws: out_of_space.
  template <class... Args>
  explicit paged_array(std::size_t count, Args&... args)
      // One T is a pointer: the slots of the endpoint's connections.
      // NOLINTNEXTLINE(bugprone-sizeof-expression)
      : bytes_(count * sizeof(T)),
        first_(static_cast<T*>(alloc::pages::allocate(bytes_, alignof(T)))) {
    if (first_ == nullptr)
      raise<out_of_space>(errc::no_buffer_space);
    for (; count_ < count; ++count_)
      ::new (static_cast<void*>(first_ + count_)) T(args...);
  }
  paged_array(const paged_array&) = delete;
  paged_array& operator=(const paged_array&) = delete;
  ~paged_array() {
    while (count_ != 0)
      first_[--count_].~T();
    alloc::pages::deallocate(first_, bytes_, alignof(T));
  }
  [[nodiscard]] std::span<T> all() const noexcept { return {first_, count_}; }

private:
  std::size_t bytes_, count_ = 0;
  T* first_;
};

// HTTP/3 on one UDP port, from the server's start to its end.
template <class Network>
class quic_port {
  // What the peer may open: requests, and its control stream, QPACK's two and one to spare; ours
  // are those three.
  static constexpr unsigned most_requests = 100; // RFC 9114 6.1: no fewer
  static constexpr unsigned one_way = 4, ours = 3;
  using storage = quic::lean_connection_storage<most_requests + one_way + ours, 64>;
  using session = quic::tls_server_session<tls::default_provider, own_identity::signer, 4096,
                                           16384>; // a chain of web::from_files, whole
  // A connection's place, and while its handshake lasts the buffer of its TLS session.
  struct place {
    explicit place(quic::connection_pools& pools) noexcept : conn(kept.memory(pools)) {}
    storage kept;
    quic::connection conn;
    lease tls;
  };

public:
  using socket_type = io::legacy_datagram_socket<typename Network::socket_type>;
  // How many connections it can have at once: they take their places at the start, each some
  // 110 KiB.
  static constexpr unsigned most_places = 256;
  // After how long without an answer a client counts as gone: a telephone may be without its
  // network for less.
  static constexpr time::duration gone_after = time::seconds(60);
  // What the system is asked to hold of the datagrams that come while the program is busy.
  static constexpr std::size_t datagrams_held = 4 * 1024 * 1024;

  // `bind` returns the network's socket at `port`, and throws what the server's constructor does.
  template <class Bind>
  quic_port(const web::limits& most, std::uint16_t port, Bind bind)
      : socket_(bind()), most_(most.connections),
        requests_(std::min(most.requests_per_connection, most_requests)),
        fields_(announce_h3(port, text_)) {}
  quic_port(const quic_port&) = delete;
  quic_port& operator=(const quic_port&) = delete;

  // The field for the answers over TCP.
  [[nodiscard]] http::prepared_view always() const noexcept { return fields_; }
  // Its connections that are open now, for web::limits::connections.
  [[nodiscard]] std::size_t open() const noexcept {
    return endpoint_ == nullptr ? 0 : endpoint_->in_use();
  }
  // At the server's end, before serving::ending: until it has ended, it is one more of the
  // connections for which the end waits.
  void is_awaited(serving& all) noexcept {
    if (endpoint_ == nullptr)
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
    const typename session::config tls{.random = chance,
                                       .clock = tls::clock_ref(clock),
                                       .certificates = who.chain(),
                                       .key = who.key(),
                                       .alpn = protocols,
                                       .cpu = cpu};
    paged_buffer_pool<> datagrams(2048), rings(8192), send_rings(32768), sessions(sizeof(session)),
        handshakes(
            static_cast<std::uint32_t>(quic::handshake_memory(handshake_buffer(who.chain()))));
    quic::connection_pools shared(rings, handshakes);
    const std::size_t count = std::min(most_, most_places);
    const paged_array<place> places(count, shared);
    const paged_array<quic::connection*> connections(count);
    for (std::size_t i = 0; i < count; ++i)
      connections.all()[i] = &places.all()[i].conn;
    // A connection that is closing makes room for a new client.
    const paged_array<quic::closed_connection> closed(count);

    handshake_maker maker{this, &tls, places.all(), &sessions, &all};
    quic::config transport{
        .entropy = random::entropy_ref(net.entropy()), .static_key = key, .cpu = cpu};
    transport.max_streams_bidi = requests_;
    transport.max_streams_uni = one_way;
    transport.send_rings = &send_rings;
    transport.handshake_timeout = all.config.head_timeout;
    // For who is gone without a word. While there is a request http3 asks the client three times in
    // this period, and one without requests has less than it: web::times::silence, twice.
    transport.idle_timeout = std::max(gone_after, all.config.idle_timeout * 2);
    quic::endpoint ep({.connection = transport, .tls = {&maker, &make, &done}}, connections.all(),
                      closed.all());
    const is_open here{this, &ep, &all};

    const http3::server_config config = config_of(all);
    http3::server_stats stats;
    quic::driver_stats driven;
    http3::server<socket_type, exec::executor, Handler> server(
        socket_, net.loop(), datagrams, all.answers, handler, *all.arenas, config, stats, driven);
    co_await server.serve(ep, all.ending.token(), all.cut.token());
    if (const std::uint64_t refused = ep.statistics().refused; refused != 0 && was_full_)
      tell(no_places_line(refused, count).view());
  }

private:
  static constexpr std::string_view protocols[] = {"h3"};

  struct handshake_maker {
    quic_port* port;
    const typename session::config* tls;
    std::span<place> places;
    paged_buffer_pool<>* sessions;
    serving* all;
  };
  // While there is an endpoint, and after it for who waits at the end.
  struct is_open {
    quic_port* port;
    serving* all;
    is_open(quic_port* of, const quic::endpoint* ep, serving* in) noexcept : port(of), all(in) {
      port->endpoint_ = ep;
    }
    is_open(const is_open&) = delete;
    is_open& operator=(const is_open&) = delete;
    ~is_open() {
      port->endpoint_ = nullptr;
      if (std::exchange(port->awaited_, false) && --all->connections == 0)
        all->gone.request_cancel();
    }
  };

  // For the endpoint: a handshake for the connection at `index`, or null, and the client is
  // refused.
  static quic::tls_session* make(void* self, std::size_t index) noexcept {
    auto& it = *static_cast<handshake_maker*>(self);
    // The new one is not yet among them.
    it.port->was_full_ |= it.port->open() + 1 >= most_places;
    const std::uint64_t open = std::uint64_t{it.all->connections} + it.port->open();
    if (it.port->most_ != no_limit && open >= it.port->most_)
      return nullptr;
    static_assert(alignof(session) <= buffer_pool::alignment);
    lease& room = it.places[index].tls;
    room = it.sessions->try_acquire();
    if (room.empty())
      return nullptr;
    return ::new (static_cast<void*>(room.storage())) session(*it.tls);
  }
  static void done(void* self, std::size_t index) noexcept {
    lease& room = static_cast<handshake_maker*>(self)->places[index].tls;
    std::launder(reinterpret_cast<session*>(room.storage()))->~session();
    crypto::wipe({room.storage(), sizeof(session)});
    room.reset();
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
  unsigned most_;                            // web::limits::connections, with those over TCP
  unsigned requests_;                        // at once, of one connection
  const quic::endpoint* endpoint_ = nullptr; // while it serves
  bool awaited_ = false;
  bool was_full_ = false; // all of most_places were taken at some time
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
