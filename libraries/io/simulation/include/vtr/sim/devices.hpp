// Simulated implementations of the async-io contracts: byte streams, datagram sockets and
// Ethernet packet devices, with configurable latency and faults. All share one op table
// (io_backend), so they exercise the same ownership machinery as the io_uring backend:
// buffers live in backend slots, completions arrive as world events, and abandoned
// operations keep their buffers until terminal completion.
//
// Errors follow decision 0096 as concepts.hpp states it for each concept: `stream`,
// `datagram_socket` and `packet_port` throw their failures (the vtr/core/failure.hpp kinds)
// and keep only their values in a completion. `legacy::datagram_socket` is the socket
// through io::legacy_datagram_socket, every code a value, and `legacy::stream` the stream
// through io::legacy_stream (stream.hpp), for callers not yet converted (the README's
// `### Errors` names them); they go when the last of those converts.
//
// Every device belongs to one io_backend, which belongs to one world; the backend must
// outlive its devices and keeps each device's shared state alive until it is destroyed,
// since scheduled events still point at it. Hosted only, like world.hpp.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/waiting.hpp>
#include <vtr/sim/backend.hpp>
#include <vtr/sim/stream.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

// ---------------------------------------------------------------------------------------
// Datagram sockets

// One datagram_network's delivery; loss and duplicate are probabilities per datagram.
struct datagram_config {
  vtr::time::duration latency = vtr::time::microseconds(100);
  vtr::time::duration jitter = vtr::time::duration::zero(); // uniform extra delay (reorders)
  double loss = 0.0;
  double duplicate = 0.0;
  // A model of ICMP port unreachable: a datagram that finds no socket bound to its
  // destination makes the sender's next receive complete with connection_refused (a pending
  // one at once), once. Off: such a datagram is dropped silently.
  bool refuse_unbound = false;
};

namespace detail {
struct datagram_net;
struct datagram_end;
} // namespace detail

// The address space datagram sockets bind in: a datagram goes to the socket bound to its
// destination, or to one bound to the wildcard address on that port, or nowhere.
class datagram_network {
public:
  datagram_network(io_backend& b, datagram_config cfg = {});
  io_backend& backend() noexcept { return *b_; }
  detail::datagram_net* impl() noexcept { return n_; }
  // The live configuration: a change applies to datagrams sent after it.
  datagram_config& config() noexcept;

private:
  io_backend* b_;
  detail::datagram_net* n_;
};

namespace detail {
// The slot_awaiter policies of a datagram socket's operations, every code in the
// completion; raising_ops makes the converted form the socket uses.
struct datagram_recv_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = datagram_end*;
  using result_type = io::completion<io::datagram_info<>>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, datagram_end* const& e);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& buffer) {
    return {std::unexpected(e), std::move(buffer)};
  }
};
struct datagram_send_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = std::pair<datagram_end*, io::ipv4_endpoint>;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend&, table_type::slot&) {}
  static result_type finish(io_backend&, table_type::slot& s) {
    if (s.result < 0)
      return {std::unexpected(decode(s.result)), std::move(s.buffer)};
    return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
  }
  static result_type fail(io::error e, vtr::lease&& buffer) {
    return {std::unexpected(e), std::move(buffer)};
  }
};
// What the datagram operations keep as values besides is_outcome's (concepts.hpp).
constexpr bool datagram_values(io::error code) noexcept { return io::is_datagram_outcome(code); }

// The socket bound at `ep` (port 0: the next unbound port, counting up from the dynamic
// range, RFC 6335), or null when the endpoint is taken.
datagram_end* bind_datagram(datagram_network& n, io::ipv4_endpoint ep);
io::ipv4_endpoint datagram_local(const datagram_end* e) noexcept;
// Unbinds `e` and ends its pending receives with closed; null afterwards.
void close_datagram(io_backend* b, datagram_end*& e) noexcept;
// What waits at `e` (datagram_socket::receive_waiting); none when it is null or closed.
std::size_t take_waiting(datagram_end* e,
                         std::span<io::waiting_datagram<io::ipv4_endpoint>> into) noexcept;
} // namespace detail

// A simulated UDP socket: io::datagram_socket, its failures thrown (decision 0096). Sends
// complete at once; received datagrams queue without a bound until read.
class datagram_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  using recv_ops = raising_ops<detail::datagram_recv_ops, &detail::datagram_values>;
  using send_ops = raising_ops<detail::datagram_send_ops, &detail::datagram_values>;
  datagram_socket() noexcept = default;
  datagram_socket(datagram_socket&& other) noexcept
      : b_(other.b_), e_(std::exchange(other.e_, nullptr)) {}
  datagram_socket& operator=(datagram_socket&& other) noexcept {
    if (this != &other) {
      close();
      b_ = other.b_;
      e_ = std::exchange(other.e_, nullptr);
    }
    return *this;
  }
  ~datagram_socket() { close(); }

  // Binds to `ep` on `network`; port 0 takes the next unbound port, counting up from the
  // dynamic range (RFC 6335).
  // Throws: state_conflict (address_in_use) when the endpoint is taken.
  static datagram_socket bind(datagram_network& network, io::ipv4_endpoint ep) {
    detail::datagram_end* end = detail::bind_datagram(network, ep);
    if (end == nullptr)
      vtr::raise<vtr::state_conflict>(io::error::address_in_use);
    datagram_socket socket;
    socket.b_ = &network.backend();
    socket.e_ = end;
    return socket;
  }

  // Values and throws as concepts.hpp's datagram_socket: connection_refused (the network's
  // model of a port unreachable, datagram_config::refuse_unbound) is a value; a receive or
  // send pending at close() or started after it throws state_conflict (closed).
  io::slot_awaiter<recv_ops> receive_from(vtr::lease buffer, io::cancel_token token = {}) {
    return {*b_, std::move(buffer), e_, token};
  }
  io::slot_awaiter<send_ops> send_to(vtr::lease buffer, io::ipv4_endpoint to,
                                     io::cancel_token token = {}) {
    return {*b_, std::move(buffer), {e_, to}, token};
  }
  // What has already come (io::waiting_datagram_socket).
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    return detail::take_waiting(e_, into);
  }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept {
    return detail::datagram_local(e_);
  }
  // Unbinds and ends pending receives (state_conflict); datagrams in flight to it are
  // dropped.
  void close() noexcept { detail::close_datagram(b_, e_); }

private:
  io_backend* b_ = nullptr;
  detail::datagram_end* e_ = nullptr; // owned by the backend; null once closed
};

// ---------------------------------------------------------------------------------------
// Ethernet segment and packet devices

// An Ethernet segment's delivery. loss, duplicate and corrupt are probabilities per frame
// and receiving port; a corrupted frame has one byte flipped by a nonzero mask.
struct link_config {
  vtr::time::duration latency = vtr::time::microseconds(20);
  vtr::time::duration jitter = vtr::time::duration::zero(); // uniform extra delay (reorders)
  double loss = 0.0;
  double duplicate = 0.0;
  double corrupt = 0.0;
  std::uint32_t tx_queue = 256; // frames in flight per port before try_transmit fails
};

namespace detail {
struct segment_impl;
struct port_impl;
} // namespace detail

// A shared Ethernet segment (hub): a frame sent by one port reaches every other port.
class ethernet_segment {
public:
  ethernet_segment(io_backend& b, link_config cfg = {});
  io_backend& backend() noexcept { return *b_; }
  detail::segment_impl* impl() noexcept { return s_; }
  // The live configuration: a change applies to frames sent after it.
  link_config& config() noexcept;

private:
  io_backend* b_;
  detail::segment_impl* s_;
};

// A NIC on a segment: io::packet_device, its failures thrown (decision 0096). It stays
// attached to the segment for the backend's life (its state is the backend's); no
// offloads. A port's queue of received frames is bounded (port_impl::rx_limit in
// devices.cpp); frames past it are dropped and counted in rx_queue_drops.
class packet_port {
public:
  packet_port(ethernet_segment& seg, io::mac_address mac);
  packet_port(const packet_port&) = delete;
  packet_port& operator=(const packet_port&) = delete;

  struct recv_ops;
  // One frame. Values: its size, canceled, no_buffer_space.
  // Throws: io_failure (io_failure) once the port has failed (fail()), pending or not.
  io::slot_awaiter<recv_ops> receive(vtr::lease l, io::cancel_token t = {});
  // Copies the frame and frees the lease at once, delivering to every other port after the
  // latency. no_buffer_space (counted in tx_dropped) with tx_queue frames in flight.
  // Throws: invalid_argument (invalid_argument) for an empty frame or one longer than the
  // MTU and the Ethernet header (and a VLAN tag: io::frame_fits); io_failure (io_failure)
  // once the port has failed. The lease is released either way.
  io::outcome<void> try_transmit(vtr::lease l);
  // The segment's tx_queue as of now, and how many of its places are taken.
  [[nodiscard]] std::size_t tx_places() const noexcept;
  [[nodiscard]] std::size_t tx_in_flight() const noexcept;
  // io::bounded_packet_device: whether so many more may be in flight.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept;
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
  // The port fails as a NIC that went away does: pending receives end with io_failure, and
  // every later receive and transmit throws it. For tests; there is no recovery.
  void fail() noexcept;

  // Frames sent and queued for receive, and those refused at try_transmit or dropped at a
  // full receive queue.
  struct stats_t {
    std::uint64_t tx_frames = 0, rx_frames = 0, tx_dropped = 0, rx_queue_drops = 0;
  };
  [[nodiscard]] const stats_t& stats() const noexcept;
  // Extra latency for every frame this port sends, on top of the segment's: paths whose
  // two directions differ (NTP's delay asymmetry).
  void set_egress_delay(vtr::time::duration d) noexcept;

private:
  io_backend* b_;
  detail::port_impl* p_; // the port's queues and counters, owned by the backend
  io::mac_address mac_;
};

// The slot_awaiter policy of packet_port::receive: converted (decision 0096), so only
// is_outcome's codes are values.
struct packet_port::recv_ops : io::packet_failures {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = detail::port_impl*;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, detail::port_impl* const& p);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& buffer) {
    return {std::unexpected(e), std::move(buffer)};
  }
};

namespace legacy {
// The datagram socket in the form from before decision 0096 (io::legacy_datagram_socket:
// every code a value), with bind returning address_in_use rather than throwing it.
class datagram_socket : public io::legacy_datagram_socket<sim::datagram_socket> {
public:
  using io::legacy_datagram_socket<sim::datagram_socket>::legacy_datagram_socket;
  // Throws: only what sim::datagram_socket::bind throws that is not a vtr::failure.
  static io::result<datagram_socket> bind(datagram_network& network, io::ipv4_endpoint ep) {
    auto bound = io::legacy_open([&] { return sim::datagram_socket::bind(network, ep); });
    if (!bound)
      return std::unexpected(bound.error());
    return datagram_socket(std::move(bound->converted()));
  }
};
} // namespace legacy

static_assert(io::datagram_socket<datagram_socket>);
static_assert(io::datagram_socket<legacy::datagram_socket>);
static_assert(io::waiting_datagram_socket<datagram_socket>);
static_assert(io::bounded_packet_device<packet_port>);
static_assert(io::blocking_event_source<world>);

} // namespace vtr::sim
