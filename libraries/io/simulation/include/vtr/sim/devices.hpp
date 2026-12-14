// Simulated implementations of the async-io contracts: byte streams, datagram sockets and
// Ethernet packet devices, with configurable latency and faults. All share one op table
// (io_backend), so they exercise the same ownership machinery as the io_uring backend:
// buffers live in backend slots, completions arrive as world events, and abandoned
// operations keep their buffers until terminal completion.
//
// Every device belongs to one io_backend, which belongs to one world; the backend must
// outlive its devices and keeps each device's shared state alive until it is destroyed,
// since scheduled events still point at it. Hosted only, like world.hpp.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <utility>
#include <vector>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

// What a simulated operation keeps in its slot.
struct op_payload {
  void* object = nullptr;   // the device endpoint a pending receive waits on (cancel finds it)
  io::ipv4_endpoint peer{}; // a received datagram's source
};

namespace detail {
// One object io_backend::make() created, deleted with its own type when this is destroyed.
// Moves (the vector of them grows), never copies. Not std::unique_ptr: <memory> costs every
// includer about 2 s of compile (it pulls <ostream> and <format>).
class owned_object {
public:
  template <class T>
  explicit owned_object(T* object) noexcept
      : object_(object), destroy_([](void* p) { delete static_cast<T*>(p); }) {}
  owned_object(owned_object&& other) noexcept
      : object_(std::exchange(other.object_, nullptr)), destroy_(other.destroy_) {}
  owned_object(const owned_object&) = delete;
  owned_object& operator=(const owned_object&) = delete;
  owned_object& operator=(owned_object&&) = delete;
  ~owned_object() {
    if (object_ != nullptr)
      destroy_(object_);
  }

private:
  void* object_;           // the object, or null once moved from
  void (*destroy_)(void*); // deletes object_ as its own type
};
} // namespace detail

// The op table (1024 slots) shared by every simulated device of one world, and the owner
// of their state. Single-threaded, as the world.
class io_backend {
public:
  using table_type = io::op_table<op_payload, 1024>;
  explicit io_backend(world& w) noexcept : w_(&w) {}
  world& w() noexcept { return *w_; }
  table_type& table() noexcept { return table_; }

  // Delivers a terminal completion as an event at the current time.
  void complete_later(io::op_id id, std::int64_t result, std::uint32_t flags = 0);
  // Delivers a terminal completion now (inside an event); resumes the waiter.
  void complete_now(io::op_id id, std::int64_t result, std::uint32_t flags = 0);

  // Objects whose lifetime must cover scheduled events are kept here.
  template <class T, class... A>
  T* make(A&&... a) {
    T* raw = new T(std::forward<A>(a)...);
    owned_.emplace_back(raw);
    return raw;
  }

  // A trace tag for a new device endpoint: per backend, so a world's trace depends only on
  // its own history (and its seed), never on what else ran in the process.
  std::uint64_t next_tag() noexcept { return ++tags_; }

private:
  world* w_;
  table_type table_;
  std::vector<detail::owned_object> owned_; // what make() created, freed with the backend
  std::uint64_t tags_ = 0;                  // the last tag next_tag() handed out
};

// Raw result encoding in slots: >= 0 success value, < 0 is -(io::error).
inline std::int64_t encode(io::error e) noexcept { return -static_cast<std::int64_t>(e); }
inline io::error decode(std::int64_t r) noexcept { return static_cast<io::error>(-r); }

// ---------------------------------------------------------------------------------------
// Byte streams

// Both ends of a stream pair share it.
struct stream_config {
  vtr::time::duration latency = vtr::time::microseconds(50); // from a write to the peer's read
  std::uint32_t max_chunk = 0; // split writes into chunks of at most this size (0: no)
  double partial_write = 0.0;  // probability that a write accepts only part
};

namespace detail {
struct stream_end;
}

// One end of a simulated byte stream (make_stream_pair): io::owned_write_stream and
// io::gather_write_stream. Writes complete at once (copied to the peer, arriving after the
// latency); reads wait for data, EOF or close.
class stream {
public:
  stream() noexcept = default;
  stream(io_backend& b, detail::stream_end* e) noexcept : b_(&b), e_(e) {}
  stream(stream&& o) noexcept : b_(o.b_), e_(std::exchange(o.e_, nullptr)) {}
  stream& operator=(stream&& o) noexcept {
    if (this != &o) {
      close();
      b_ = o.b_;
      e_ = std::exchange(o.e_, nullptr);
    }
    return *this;
  }
  ~stream() { close(); }

  struct read_ops;
  struct write_ops;
  struct owned_write_ops;
  io::slot_awaiter<read_ops> read(vtr::lease l, io::cancel_token t = {});
  // The option (decision 0027) applies when the whole region is accepted: the stream does
  // not buffer, so flush is none; flush_and_shutdown_write delivers EOF after the data.
  // Writes after a shutdown (either form) fail with invalid_argument.
  io::slot_awaiter<write_ops> write(vtr::lease l, io::cancel_token t = {},
                                    io::write_option o = io::write_option::none);
  // io::owned_write_stream: the whole region is sent (never partly) and the lease released.
  io::slot_awaiter<owned_write_ops> write_owned(vtr::lease l, io::cancel_token t = {},
                                                io::write_option o = io::write_option::none);
  // io::gather_write_stream: the table's unsent ranges, flattened and sent as one write
  // (partial writes as for write()).
  struct gather_write_ops;
  io::slot_awaiter<gather_write_ops> write_gather(vtr::lease l, io::cancel_token t = {},
                                                  io::write_option o = io::write_option::none);
  // Sends EOF after the data written so far; closed after close(). Repeating it is a no-op.
  io::result<void> shutdown_write();
  // Shuts writes down, drops unread data and fails this end's pending reads with closed;
  // the peer's later writes fail with connection_reset.
  void close();
  // io::abortable_stream: closes as close() does, but the peer gets a reset instead of
  // EOF: after the data already written (the latency later), its reads fail with
  // connection_reset.
  void abort() noexcept;
  // The options of the writes accepted so far, for tests to assert on.
  struct option_counts {
    std::uint32_t none = 0, flush = 0, flush_and_shutdown_write = 0;
  };
  [[nodiscard]] option_counts write_options() const noexcept;
  // The other end's, for a test that handed that end to the code under test.
  [[nodiscard]] option_counts peer_write_options() const noexcept;

private:
  io_backend* b_ = nullptr;
  detail::stream_end* e_ = nullptr; // this end's state, owned by the backend; null once closed
};

// Two connected stream ends on `b`.
std::pair<stream, stream> make_stream_pair(io_backend& b, stream_config cfg = {});

// The slot_awaiter policies of stream's operations.

struct stream::read_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = detail::stream_end*;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, detail::stream_end* const& e);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& l) {
    return {std::unexpected(e), std::move(l)};
  }
};
struct stream::write_ops : stream::read_ops {
  struct params_type {
    detail::stream_end* e;
    io::write_option o;
  };
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend&, table_type::slot&) {} // writes complete inline
  static io::result<bool> send(io_backend& b, table_type::slot& s, const params_type& p,
                               bool allow_partial);
  static io::result<bool> send(io_backend& b, table_type::slot& s, const params_type& p,
                               bool allow_partial, std::span<const std::byte> data);
};
struct stream::gather_write_ops : stream::write_ops {
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
};
struct stream::owned_write_ops : stream::write_ops {
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static result_type finish(io_backend& b, table_type::slot& s);
};

// ---------------------------------------------------------------------------------------
// Datagram sockets

// One datagram_network's delivery; loss and duplicate are probabilities per datagram.
struct datagram_config {
  vtr::time::duration latency = vtr::time::microseconds(100);
  vtr::time::duration jitter = vtr::time::duration::zero(); // uniform extra delay (reorders)
  double loss = 0.0;
  double duplicate = 0.0;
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

private:
  io_backend* b_;
  detail::datagram_net* n_;
};

// A simulated UDP socket: io::datagram_socket. Sends complete at once; received datagrams
// queue without a bound until read.
class datagram_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  datagram_socket() noexcept = default;
  datagram_socket(datagram_socket&& o) noexcept : b_(o.b_), e_(std::exchange(o.e_, nullptr)) {}
  datagram_socket& operator=(datagram_socket&& o) noexcept {
    if (this != &o) {
      close();
      b_ = o.b_;
      e_ = std::exchange(o.e_, nullptr);
    }
    return *this;
  }
  ~datagram_socket() { close(); }

  // Binds to `ep`; port 0 takes the next unbound port, counting up from the dynamic range
  // (RFC 6335). address_in_use when the endpoint is taken.
  static io::result<datagram_socket> bind(datagram_network& n, io::ipv4_endpoint ep);

  struct recv_ops;
  struct send_ops;
  io::slot_awaiter<recv_ops> receive_from(vtr::lease l, io::cancel_token t = {});
  io::slot_awaiter<send_ops> send_to(vtr::lease l, io::ipv4_endpoint to, io::cancel_token t = {});
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  // Unbinds and fails pending receives with closed; datagrams in flight to it are dropped.
  void close();

private:
  io_backend* b_ = nullptr;
  detail::datagram_end* e_ = nullptr; // owned by the backend; null once closed
};

// The slot_awaiter policies of datagram_socket's operations.

struct datagram_socket::recv_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = detail::datagram_end*;
  using result_type = io::completion<io::datagram_info<>>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s,
                                 detail::datagram_end* const& e);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& l) {
    return {std::unexpected(e), std::move(l)};
  }
};
struct datagram_socket::send_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = std::pair<detail::datagram_end*, io::ipv4_endpoint>;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend&, table_type::slot&) {}
  static result_type finish(io_backend&, table_type::slot& s) {
    if (s.result < 0)
      return {std::unexpected(decode(s.result)), std::move(s.buffer)};
    return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
  }
  static result_type fail(io::error e, vtr::lease&& l) {
    return {std::unexpected(e), std::move(l)};
  }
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

// A NIC on a segment: io::packet_device. It stays attached to the segment for the
// backend's life (its state is the backend's); no offloads. A port's queue of received
// frames is bounded (port_impl::rx_limit in devices.cpp); frames past it are dropped and
// counted in rx_queue_drops.
class packet_port {
public:
  packet_port(ethernet_segment& seg, io::mac_address mac);
  packet_port(const packet_port&) = delete;
  packet_port& operator=(const packet_port&) = delete;

  struct recv_ops;
  io::slot_awaiter<recv_ops> receive(vtr::lease l, io::cancel_token t = {});
  // Copies the frame and frees the lease at once, delivering to every other port after the
  // latency. no_buffer_space (counted in tx_dropped) with tx_queue frames in flight.
  io::result<void> try_transmit(vtr::lease l);
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }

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

// The slot_awaiter policy of packet_port::receive.

struct packet_port::recv_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = detail::port_impl*;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, detail::port_impl* const& p);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& l) {
    return {std::unexpected(e), std::move(l)};
  }
};

static_assert(io::owned_write_stream<stream>);
static_assert(io::gather_write_stream<stream>);
static_assert(io::abortable_stream<stream>);
static_assert(io::datagram_socket<datagram_socket>);
static_assert(io::packet_device<packet_port>);
static_assert(io::blocking_event_source<world>);

} // namespace vtr::sim
