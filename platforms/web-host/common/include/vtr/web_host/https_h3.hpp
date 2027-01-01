// HTTP/3 on every web host (decision 0125 item 8; decision 0108 items 14 and 17): the
// option `web::h3` and what a host's HTTPS part serves with it, `h3_service`: a QUIC
// endpoint on UDP at the HTTPS port, TLS 1.3 over QUIC with ALPN "h3" (RFC 9001; RFC 9114
// 3.1) from the HTTPS part's credentials, and http3::server answering through the same
// handler HTTP/1.1 and HTTP/2 do, so one route table answers all three. With it the host
// announces HTTP/3 by Alt-Svc on TCP (<vtr/web_host/alt_svc.hpp>). Included by
// <vtr/web/h3.hpp> only: an application without web::h3 links no QUIC, QPACK or HTTP/3.
//
// Memory: the endpoint's connection slots (h3_slot: a QUIC connection and the records of its
// streams and sent packets; `web::h3::connections` of them), with the records of closed
// connections (h3_closed_per_connection per slot), are one block from the heap of the arena memory
// serve is given, taken when serve starts and given back when it returns (refused: nothing is
// served over HTTP/3, counted in slot_refusals). Each connection's HTTP/3 state, request records
// and arenas come from that memory too, the datagrams from the host's datagram pool, the responses'
// buffers from its response pool (http3::server, "Memory").
//
// The rest a connection takes when it needs it, from the service's own pools (h3_buffers), which
// hold nothing at first and at most `web::h3::buffer_bytes` (quic/connection_memory.hpp): the
// buffers and the TLS session of a handshake until it is confirmed, a ring of h3_ring for each
// direction of a stream while bytes lie in it, and one of h3_send_ring for a long answer. An idle
// connection holds none of them.
//
// A dry pool or heap is answered at once (decision 0124): a refused connection state closes it, a
// refused request is a 503, a handshake without memory is refused (after a Retry, so that invented
// addresses take none from real clients), and an answer without a ring is reset. A free slot is
// what admits a QUIC connection; the endpoint refuses one past them (endpoint_stats::refused). A
// dry datagram pool drops the datagram (quic::driver's reserve buffer) and counts it
// (`no_datagram_buffer`).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/web_host/alt_svc.hpp>
#include <vtr/web_host/crypto_features.hpp>
#include <vtr/web_host/h3_handshakes.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The option (a host_option, decision 0104): HTTP/3 on UDP at the HTTPS port. Requires
// web::https in the same set (each host's part refuses it alone at compile time).
struct h3 {
  static constexpr web_host::option_needs needs{.udp_sockets = 1};
  // QUIC connections served at once (the endpoint's slots), 1 or more.
  unsigned connections = 4;
  // The most bytes that all connections' buffers take together (web_host::h3_buffers, which
  // has the least that it can be), whatever the clients do. Unset, the memory there is
  // decides. Past it a new client is refused, a request's answer is reset, and a connection
  // that holds a buffer for 10 s without progress gives way to one that needs it.
  std::size_t buffer_bytes = ~std::size_t{0};
};

} // namespace vtr::web

namespace vtr::web_host {

// The ALPN offered over QUIC (RFC 9114 3.1).
inline constexpr std::string_view h3_alpn[] = {"h3"};
// Request streams a peer may open at once (initial_max_streams_bidi), and unidirectional
// ones (its control stream and QPACK's two, and one spare).
inline constexpr std::uint64_t h3_request_streams = 8;
inline constexpr std::uint64_t h3_unidirectional_streams = 4;
// What a QUIC connection always holds: records for 16 streams (the peer's 8 + 4 and our 3) and
// for 64 packets in flight.
using h3_storage = quic::lean_connection_storage<16, 64>;
// A stream's ring in each direction, its flow-control window; and the CRYPTO data that a
// handshake has room for, per level and direction.
inline constexpr std::uint32_t h3_ring = 8192;
inline constexpr std::size_t h3_crypto_ring = 4096;
// The send ring of a stream with more to send than its own: what a long answer has on its
// way in each round of the client's acknowledgements, which clients delay.
inline constexpr std::uint32_t h3_send_ring = 32768;
// Over the HTTPS part's provider (tls_provider_for<true>): its tls::server type is this
// session's, linked once (decision 0217).
using h3_tls = quic::tls_server_session<tls_quic_provider, tls_signer>;

// The endpoint's records of closed connections, per slot (quic::closed_connection): a slot
// whose connection is closing or draining serves a new client while its record answers
// for the old one, so a burst of connections that fail (h3spec opens a dozen in two
// seconds, each closing for three PTOs) does not hold every slot.
inline constexpr std::size_t h3_closed_per_connection = 4;

// The bytes that a paged_buffer_pool of `size`-byte buffers takes for its first one.
constexpr std::size_t h3_first_of(std::size_t size) noexcept {
  constexpr std::size_t step = buffer_pool::alignment;
  return (size + step - 1) / step * step *
         paged_buffer_pool<>::slab_count(static_cast<std::uint32_t>(size));
}

// The buffers that the connections share, taken when one needs them, with at most `limit`
// bytes in all. A quarter of it is for the handshakes: they end by themselves, so new clients
// get in however long the streams hold the rest. Panics when `limit` is below `least`. The
// pools' own records (alloc::default_pool, a few dozen bytes for each slab) are not counted.
struct h3_buffers {
  using limited = alloc::limited<alloc::pages>;
  using pool = paged_buffer_pool<alloc::allocator_ref<limited>>;

  // One handshake at a time, and with it a slab of rings and more.
  static constexpr std::size_t least =
      4 * (h3_first_of(quic::handshake_memory(h3_crypto_ring)) + h3_first_of(sizeof(h3_tls)));
  static_assert(least - least / 4 >= h3_first_of(h3_ring) + h3_first_of(h3_send_ring));

  explicit h3_buffers(std::size_t limit) noexcept
      : for_streams(limit - limit / 4), for_handshakes(limit / 4) {
    if (limit < least)
      vtr::panic("web::h3: buffer_bytes holds not even one handshake");
  }

  limited for_streams, for_handshakes;
  pool rings{h3_ring, for_streams};           // the streams'
  pool send_rings{h3_send_ring, for_streams}; // the long answers'
  pool handshakes{static_cast<std::uint32_t>(quic::handshake_memory(h3_crypto_ring)),
                  for_handshakes};
  pool sessions{sizeof(h3_tls), for_handshakes}; // the handshakes' TLS sessions
  quic::connection_pools shared{rings, handshakes};
};

// One endpoint slot: a QUIC connection over its storage, and while its handshake lasts the
// buffer in which its TLS session lies (h3_service's make and done).
struct h3_slot {
  explicit h3_slot(quic::connection_pools& pools) noexcept : conn(storage.memory(pools)) {}

  h3_storage storage;
  quic::connection conn;
  lease tls;
};

// HTTP/3 on one UDP socket (the header comment), over `Socket` (failures as values:
// io::legacy_datagram_socket) and `Timers`. Built once and never moved (its slots' TLS
// sessions point at its config).
template <io::datagram_socket Socket, io::timer_service Timers>
class h3_service {
public:
  // The memory one connection slot holds while serve runs, taken or not (the slot, the pointer
  // to its connection the endpoint reads, and its share of the endpoint's records of closed
  // connections).
  static constexpr std::size_t slot_bytes =
      sizeof(h3_slot) + sizeof(quic::connection*) +
      h3_closed_per_connection * sizeof(quic::closed_connection);
  // The most a connection can hold with it: a ring in both directions of each stream, one each
  // for the tickets, the client's CRYPTO data and the read key before a key update, and a long
  // answer on each request stream. What the boot report counts per connection. (A handshake,
  // before there are streams, takes less.)
  static constexpr std::size_t slot_most =
      slot_bytes + (2 * std::tuple_size_v<decltype(h3_storage::streams)> + 3) * h3_ring +
      h3_request_streams * h3_send_ring;

  // Instantiates the DRBG from `entropy` and builds the signer from `credentials`, which
  // must outlive the service, as must the source behind `entropy` (the DRBG reseeds from it,
  // and QUIC's connection IDs come from it). Panics as https_server's constructor does, when
  // the option's `connections` is 0 or its `buffer_bytes` below h3_buffers::least, or when the
  // entropy cannot give the static key.
  h3_service(const web::tls_credentials& credentials, random::entropy_ref entropy,
             tls::clock_ref clock, const web::h3& option) noexcept
      : drbg_(drbg_or_panic(entropy)), signer_(signer_or_panic(credentials)),
        tls_cfg_{.random = drbg_,
                 .clock = clock,
                 .certificates = credentials.chain,
                 .key = signer_,
                 .cpu = cpu_crypto_features()},
        entropy_(entropy), connections_(option.connections), buffer_bytes_(option.buffer_bytes) {
    tls_cfg_.alpn = h3_alpn;
    if (connections_ == 0)
      vtr::panic("web::h3: no connections");
    if (!entropy_.fill(static_key_))
      vtr::panic("web::h3: no static key (the entropy source failed)");
  }
  h3_service(const h3_service&) = delete;
  h3_service& operator=(const h3_service&) = delete;

  // Takes the slots' block from `memory` for the next serve: false, counted in
  // slot_refusals, when the heap refuses it (HTTP/3 is then neither served nor announced).
  // Panics when the block is already held.
  bool reserve(alloc::arena_memory& memory) noexcept {
    VTR_ASSERT(slots_ == nullptr);
    void* place = memory.take(memory.ctx, slots_bytes(), alignof(h3_slot));
    if (place == nullptr) {
      ++slot_refusals_;
      return false;
    }
    slots_ = static_cast<h3_slot*>(place);
    return true;
  }
  // Whether reserve holds the block (serve has not returned since).
  [[nodiscard]] bool reserved() const noexcept { return slots_ != nullptr; }

  // Serves HTTP/3 on `socket` until `stop`, answering through `handler` (which must outlive the
  // call), its datagrams from `datagrams`, its responses' buffers from `responses`, its state and
  // arenas from `memory`, whose block reserve took (returns at once without one); of `http` (the
  // TCP server's, which must outlive the call) the server field on every response, the request
  // bodies' limit (limits.max_body: 413 past it), how long a pulled body's read waits
  // (body_timeout: 408) and what ends the last answers after the stop (cut). Gives the block back.
  // With `reports` an event log's (reports_anything), each connection's handshake is an operation
  // there (h3_handshakes.hpp); without, nothing of that is built.
  template <class Handler, class Reports = no_reports>
  vtr::task<void> serve(Socket& socket, Timers& timers, buffer_pool& datagrams,
                        buffer_pool& responses, Handler& handler, alloc::arena_memory& memory,
                        const http::server_config& http, io::cancel_token stop,
                        const Reports& reports = {}) {
    if (slots_ == nullptr)
      co_return;
    const std::size_t bytes = slots_bytes();
    auto** connections = reinterpret_cast<quic::connection**>(slots_ + connections_);
    for (unsigned i = 0; i < connections_; ++i)
      connections[i] = &(::new (slots_ + i) h3_slot(buffers_.shared))->conn;
    static_assert(alignof(quic::closed_connection) <= alignof(quic::connection*));
    auto* closed = reinterpret_cast<quic::closed_connection*>(connections + connections_);
    const std::size_t closed_count = connections_ * h3_closed_per_connection;
    for (std::size_t i = 0; i < closed_count; ++i)
      ::new (closed + i) quic::closed_connection{};
    {
      quic::endpoint ep(
          quic::endpoint_config{.connection = quic_config(), .tls = {this, &make, &done}},
          std::span<quic::connection* const>(connections, connections_),
          std::span<quic::closed_connection>(closed, closed_count));
      http3::server_config cfg{};
      cfg.server_name = http.server_name;
      cfg.protocol.max_body = http.limits.max_body;
      cfg.read_timeout = http.body_timeout;
      // A response the client stops taking, as HTTP/1.1's write_timeout bounds a send it
      // does not take (and HTTP/2's window_timeout a closed window).
      cfg.stall_timeout = http.write_timeout;
      cfg.cut = http.cut;
      endpoint_ = &ep;
      if constexpr (reports_events<Reports>) {
        h3_handshakes watch(*reports.events, ep.slots(), memory);
        if constexpr (requires(Handler& h) { h.told_stream(nullptr, 0u); }) {
          // The logged handler, told each call's connection (h3_told).
          h3_told<Handler, decltype(watch)> told(handler, watch);
          http3::server<Socket, Timers, decltype(told)> server(
              socket, timers, datagrams, responses, told, memory, cfg, stats_, driver_stats_);
          co_await server.serve(ep, stop, watch);
        } else {
          http3::server<Socket, Timers, Handler> server(
              socket, timers, datagrams, responses, handler, memory, cfg, stats_, driver_stats_);
          co_await server.serve(ep, stop, watch);
        }
      } else {
        (void)reports;
        http3::server<Socket, Timers, Handler> server(socket, timers, datagrams, responses, handler,
                                                      memory, cfg, stats_, driver_stats_);
        co_await server.serve(ep, stop);
      }
      endpoint_stats_ = ep.statistics();
      endpoint_ = nullptr;
    }
    for (unsigned i = 0; i < connections_; ++i)
      slots_[i].~h3_slot();
    memory.give(memory.ctx, slots_, bytes, alignof(h3_slot));
    slots_ = nullptr;
  }

  // The counters, as `h3.*` (examples/web-app/report.hpp's emit).
  template <class Emit>
  void report(Emit&& emit) const {
    const quic::endpoint_stats ep = endpoint_stats();
    const telemetry::counter c[] = {{"connections", stats_.connections},
                                    {"requests", stats_.requests},
                                    {"responses", stats_.responses},
                                    {"handler_failures", stats_.handler_failures},
                                    {"peer_resets", stats_.peer_resets},
                                    {"refused_connections", stats_.refused_connections},
                                    {"refused_requests", stats_.refused_requests},
                                    {"no_response_buffer", stats_.no_response_buffer},
                                    {"write_timeouts", stats_.write_timeouts},
                                    {"stall_timeouts", stats_.stall_timeouts},
                                    telemetry::peak("running_peak", stats_.running_peak),
                                    {"quic_accepted", ep.accepted},
                                    {"quic_refused", ep.refused},
                                    {"quic_retries", ep.retries},
                                    {"quic_gave_way", buffers_.shared.gave_way()},
                                    {"datagrams_in", driver_stats_.datagrams_in},
                                    {"datagrams_out", driver_stats_.datagrams_out},
                                    {"no_datagram_buffer", driver_stats_.no_buffer},
                                    {"slot_refusals", slot_refusals_}};
    emit("h3", std::span<const telemetry::counter>(c));
  }
  [[nodiscard]] const http3::server_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const quic::driver_stats& driver_stats() const noexcept { return driver_stats_; }
  // The endpoint's counters: live while serve runs, the last ones after.
  [[nodiscard]] quic::endpoint_stats endpoint_stats() const noexcept {
    return endpoint_ != nullptr ? endpoint_->statistics() : endpoint_stats_;
  }
  [[nodiscard]] unsigned connections() const noexcept { return connections_; }
  // The most memory that the connections can hold at once: each slot, and what they use.
  static constexpr std::uint64_t most_bytes(unsigned connections, std::size_t buffer_bytes) {
    const std::uint64_t used = std::uint64_t{connections} * (slot_most - slot_bytes);
    return std::uint64_t{connections} * slot_bytes + std::min<std::uint64_t>(used, buffer_bytes);
  }
  [[nodiscard]] std::uint64_t most_bytes() const noexcept {
    return most_bytes(connections_, buffer_bytes_);
  }
  // Serve runs whose slots the heap refused (reserve).
  [[nodiscard]] std::uint64_t slot_refusals() const noexcept { return slot_refusals_; }

private:
  // The slots' block: the slots, then a pointer to each one's connection, then the records
  // of closed connections (trivially destructible: nothing ends them).
  [[nodiscard]] std::size_t slots_bytes() const noexcept { return connections_ * slot_bytes; }
  quic::config quic_config() noexcept {
    quic::config c{.entropy = entropy_, .static_key = static_key_, .cpu = cpu_crypto_features()};
    c.max_streams_bidi = h3_request_streams;
    c.max_streams_uni = h3_unidirectional_streams;
    c.send_rings = &buffers_.send_rings;
    return c;
  }
  // The endpoint's TLS factory: a fresh handshake for each connection of slot `index`, null
  // (the client is refused) when there is no memory for one; and its end.
  static quic::tls_session* make(void* self, std::size_t index) noexcept {
    static_assert(alignof(h3_tls) <= buffer_pool::alignment);
    auto* service = static_cast<h3_service*>(self);
    lease& place = service->slots_[index].tls;
    VTR_ASSERT(place.empty());
    place = service->buffers_.sessions.try_acquire();
    if (place.empty())
      return nullptr;
    return ::new (static_cast<void*>(place.storage())) h3_tls(service->tls_cfg_);
  }
  static void done(void* self, std::size_t index) noexcept {
    lease& place = static_cast<h3_service*>(self)->slots_[index].tls;
    std::launder(reinterpret_cast<h3_tls*>(place.storage()))->~h3_tls();
    crypto::wipe({place.storage(), sizeof(h3_tls)}); // its scratch too
    place.reset();
  }

  crypto::hmac_drbg drbg_;  // the handshakes' randomness, reseeded from the entropy source
  const tls_signer signer_; // the leaf's key
  h3_tls::config tls_cfg_;  // every slot's TLS sessions read it
  random::entropy_ref entropy_;
  std::array<std::byte, 32> static_key_{}; // QUIC's stateless reset and Retry token key
  unsigned connections_;
  std::size_t buffer_bytes_; // web::h3's
  h3_buffers buffers_{buffer_bytes_};
  h3_slot* slots_ = nullptr;                 // while serve runs
  const quic::endpoint* endpoint_ = nullptr; // while serve runs
  quic::endpoint_stats endpoint_stats_{};    // the endpoint's, when serve returned
  http3::server_stats stats_{};              // the HTTP/3 server's, over every run
  quic::driver_stats driver_stats_{};        // the datagram driver's
  std::uint64_t slot_refusals_ = 0;          // serve runs whose slots the heap refused
};

// How many bytes of waiting datagrams a host on an operating system asks it to hold on the one
// socket that serves every HTTP/3 connection. The systems' defaults hold about a hundred
// datagrams, which is less than a thousand clients send at once.
inline constexpr std::size_t h3_datagrams_held = 4 * 1024 * 1024;

// What a host's HTTPS part holds for web::h3: the Alt-Svc sets for its HTTPS port, the
// service, the UDP socket the part binds at that port (`Socket`), and the datagrams' pool,
// which takes pages as the load asks (decision 0113 item 7).
template <io::datagram_socket Socket, io::timer_service Timers>
struct h3_side {
  // The service over `credentials` (as h3_service's constructor), announced at `port`,
  // with HTTP/2 among the plain port's alternatives when `h2`.
  h3_side(const web::tls_credentials& credentials, random::entropy_ref entropy,
          tls::clock_ref clock, const web::h3& option, std::uint16_t port, bool h2) noexcept
      : alt(port, h2), service(credentials, entropy, clock, option) {}

  // The HTTPS server `tcp` (https_server) on `plain` and `secure` and HTTP/3 on `socket`,
  // until `stop`: the plain port's responses carry the plain set's Alt-Svc, TCP's at the
  // HTTPS port the TLS set's (and an HTTP/2 connection there its ALTSVC frame,
  // h3_announced_handler), HTTP/3's none; when the service's slots are refused, HTTP/3
  // is not served and neither TCP port announces anything (decision 0108 item 17). The
  // other arguments are https_server::serve's.
  template <class Server, class Plain, class Secure, class Spawner, class Handler, class Frames>
  vtr::task<void> serve(Server& tcp, Plain& plain, Secure& secure, Timers& timers, Spawner& sp,
                        buffer_pool& cp, buffer_pool& rp, Handler& handler,
                        const http::server_config& cfg, http::server_stats& st,
                        io::cancel_token stop, Frames& frames, alloc::arena_memory& memory) {
    static constexpr http::prepared_view nothing{};
    const bool served = service.reserve(memory);
    announced_handler<Handler> on_plain(handler, served ? alt.plain() : nothing);
    h3_announced_handler<Handler> on_tls(handler, served ? alt.tls() : nothing,
                                         served ? alt.h3_value() : std::string_view{});
    co_await when_all(
        tcp.serve(plain, secure, timers, sp, cp, rp, on_plain, on_tls, cfg, st, stop, frames,
                  memory),
        service.serve(*socket, timers, datagrams, rp, handler, memory, cfg, stop, tcp.reports()));
  }

  alt_svc alt;
  h3_service<Socket, Timers> service;
  std::optional<Socket> socket; // bound by the part; none: the part does not start
  paged_buffer_pool<> datagrams{2048};
};

} // namespace vtr::web_host
