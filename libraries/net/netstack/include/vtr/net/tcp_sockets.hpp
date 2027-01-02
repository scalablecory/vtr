// The stack's TCP streams and listeners: `tcp_stream` and `tcp_listener` (IPv4), `tcp6_stream`
// and `tcp6_listener` (dual-stack, decision 0043), handles to a slot of a net::stack (stack.hpp,
// which includes this and opens them: stack::tcp_listen, tcp6_listen, tcp_connect). Values and
// throws are concepts.hpp's byte_stream's and stream_listener's (README, Errors); the bodies are
// in detail/stack_awaiters.hpp and src/stack_streams.cpp.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/receive_stream.hpp>
#include <vtr/net/detail/stack_waits.hpp>
#include <vtr/net/tcp_waits.hpp>
#include <vtr/tcp/tcp.hpp>

namespace vtr::net {

class stack;

namespace detail {
// A tcp_stream::wait for more than a byte also hears when its connection never holds so many:
// `goes_on` is false then. Else the part that came moves out of the receive buffers.
// Called through a pointer: a program without such waits links nothing of it.
struct look_wait_node : read_wait_node {
  bool (*goes_on)(tcp::connection& on, std::uint32_t beyond) noexcept = nullptr;
};
} // namespace detail

// A connection with IPv4 endpoints.
class tcp_stream {
public:
  using endpoint_type = io::ipv4_endpoint;
  tcp_stream() noexcept = default;
  tcp_stream(tcp_stream&& o) noexcept
      : s_(std::exchange(o.s_, nullptr)), id_(std::exchange(o.id_, {})) {}
  tcp_stream& operator=(tcp_stream&& o) noexcept; // closes this one first
  ~tcp_stream() { close(); }

  class read_awaiter;
  class write_awaiter;
  read_awaiter read(vtr::lease l, io::cancel_token t = {}) noexcept;
  // io::receive_stream: the bytes are looked at in the stack's receive buffers. A wait for more
  // than lies together has them joined in a buffer with room for twice as many, so that few are
  // copied again when more come; one with more room than a receive buffer has is from the page
  // heap. So is a small part of what a wait wants while its rest hasn't come: it moves there, out
  // of the receive buffers, when the wait begins or the part comes. A lease of take() holds its
  // buffer whole, also for one byte; it may outlive the stream and the stack, not the pool of
  // receive buffers, and ends on the stack's core. `full`: `beyond` is the connection's window, or
  // less than a segment and a step of its scale short of it. A wait and a read are one reader: one
  // at a time.
  class wait_awaiter;
  wait_awaiter wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept;
  [[nodiscard]] std::span<const std::byte> data() const noexcept;
  void consume(std::size_t bytes) noexcept;
  [[nodiscard]] vtr::lease take(std::size_t bytes) noexcept;
  // Full segments go at once, whatever the mode. A shorter tail waits: with io::write for the end
  // of the stack's turn, with the other writes of that turn (the stack's next poll(), or the end of
  // the one that runs); with io::more for a write or an end that follows, with no limit in time;
  // with io::flush for nothing. A send buffer of fewer than four segments holds nothing. io::end
  // queues the FIN before the data goes out, so it rides on the last segment when the window has
  // room. A flush or an end applies when the write takes its whole region; else it counts as
  // io::write. Writes after a shutdown (either form) throw state_conflict (closed).
  write_awaiter write(vtr::lease l, io::cancel_token t = {}, io::write_mode o = io::write) noexcept;
  // write() with `watch` told what the write waits on when it waits (tcp_waits.hpp).
  template <tcp_watch W>
  watched_awaiter<write_awaiter, W> write(vtr::lease bytes, io::cancel_token token,
                                          io::write_mode mode, W& watch) noexcept;
  // Sends the lease without copying it into the send ring; it is released once the peer
  // acknowledged its bytes (io::owned_write_stream). At most tcp::send_buffer::max_ranges
  // leases (and copied-write ranges) are outstanding per connection; beyond that it waits.
  write_awaiter write_owned(vtr::lease l, io::cancel_token t = {},
                            io::write_mode o = io::write) noexcept;
  // io::gather_write_stream: the table's unsent ranges are copied into the send ring in
  // order, as far as it has room (a partial write, as write() makes); the mode as for
  // write(), once all of them are taken.
  write_awaiter write_gather(vtr::lease l, io::cancel_token t = {},
                             io::write_mode o = io::write) noexcept;
  void shutdown_write(); // Throws: state_conflict (closed) on a closed stream.
  // close(): orderly if all received data was read. Otherwise what is written goes first, as far
  // as the windows and the card take it at once, and then a reset (RST), which drops the rest.
  // It finishes in the background. Pending application operations end closed before protocol drain;
  // bytes already delivered into a read's lease retain their successful completion.
  // abort() (io::abortable_stream): a reset whatever was read (RFC 9293
  // 3.10.5), unsent data dropped; counted in stack_stats::tcp_aborted.
  // After either, the stack holds none of the leases that write_owned took: their pool may end.
  void close() noexcept;
  void abort() noexcept;
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  [[nodiscard]] bool valid() const noexcept { return s_ != nullptr; }
  // Per-connection options (RFC 1122 4.2.3.4, 4.2.3.2, 4.2.3.6): Nagle off (the
  // default), delayed ACK off, keep-alive on. Defaults come from stack_config::tcp.
  void set_nodelay(bool on) noexcept;
  void set_quickack(bool on) noexcept;
  void set_keepalive(bool on) noexcept;
  // IP TTL of this connection's segments (1 to 255); 0 goes back to stack_config::ttl.
  void set_ttl(std::uint8_t ttl) noexcept;
  // Marks everything written so far as urgent (RFC 9293 3.8.5; sent with URG).
  void mark_urgent() noexcept;
  // Readable bytes before the peer's urgent mark, if urgent data is pending.
  [[nodiscard]] std::optional<std::size_t> urgent_offset() const noexcept;
  // Sequence marks (modulo 2^32) of the bytes written, sent and acknowledged: those written so
  // far are handed to the device once `sent` reaches this `written`, and acknowledged once
  // `acknowledged` does, by serial comparison (an event log's request ends when its response
  // is on its way). `sent` moves only as the stack hands a segment to its transmit function.
  // Empty on a closed stream.
  struct marks {
    std::uint32_t written = 0;
    std::uint32_t sent = 0;
    std::uint32_t acknowledged = 0;
    // What is unsent waits for no window and no card: only for more to be written (io::more), or
    // for the end of the stack's turn.
    bool held = false;
  };
  [[nodiscard]] std::optional<marks> send_marks() const noexcept;
  // Waits until the stack has sent something of this connection, heard from its peer or ended
  // it: `true`, and send_marks() says what is so then. Several changes before the caller runs
  // are one. What the caller's own flush sends isn't told: look at the marks after a write, then
  // wait. `false` at once on a closed stream, when it is closed meanwhile, and when `token`
  // is canceled. One waits at a time; the stream may move meanwhile.
  class change_awaiter;
  change_awaiter changed(io::cancel_token token = {}) const noexcept;
  // What a write that found no room would wait on now (tcp_waits.hpp): the peer's window when
  // it is 0, until the next zero-window probe, else acknowledgments, until the retransmission
  // timer. Empty on a closed stream.
  [[nodiscard]] std::optional<tcp_wait> send_wait() const noexcept;
  // The stack this stream's connection is on (null for a default-constructed stream).
  [[nodiscard]] stack* owner() const noexcept { return s_; }

private:
  friend class stack;
  friend class tcp_listener;
  friend class tcp6_stream;
  tcp_stream(stack* s, detail::handle_id id) noexcept : s_(s), id_(id) {}
  stack* s_ = nullptr;
  detail::handle_id id_{};
};

class tcp_stream::read_awaiter {
public:
  read_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
      : s_(s), id_(id), l_(std::move(l)), t_(t) {}
  read_awaiter(const read_awaiter&) = delete;
  ~read_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<std::size_t> await_resume();

private:
  stack* s_;
  detail::handle_id id_;
  vtr::lease l_;
  io::cancel_token t_;
  detail::read_wait_node w_{};
  bool sink_offered_ = false; // the connection may write into l_'s spare region
};

// What tcp_stream::wait gives to `co_await`. It holds the connection's number, not the stream.
class tcp_stream::wait_awaiter {
public:
  wait_awaiter(stack* owner, detail::handle_id id, std::size_t beyond,
               io::cancel_token stop) noexcept
      : s_(owner), id_(id), stop_(stop), beyond_(beyond) {}
  wait_awaiter(const wait_awaiter&) = delete;
  ~wait_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> reader) noexcept;
  io::arrival await_resume();

private:
  stack* s_;
  detail::handle_id id_;
  io::cancel_token stop_;
  std::size_t beyond_;
  detail::look_wait_node w_{};
};
inline tcp_stream::wait_awaiter tcp_stream::wait(std::size_t beyond,
                                                 io::cancel_token stop) noexcept {
  return {s_, id_, beyond, stop};
}

class tcp_stream::write_awaiter {
public:
  write_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t, bool owned,
                io::write_mode o, bool gather = false) noexcept
      : s_(s), id_(id), l_(std::move(l)), t_(t), owned_(owned), gather_(gather), opt_(o) {}
  write_awaiter(const write_awaiter&) = delete;
  ~write_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<std::size_t> await_resume();
  // What it waits on, once suspended (watched_awaiter): the stream's send_wait().
  [[nodiscard]] tcp_wait wait_now() const noexcept;

private:
  friend class stack;
  stack* s_;
  detail::handle_id id_;
  vtr::lease l_;
  io::cancel_token t_;
  wait_node w_{};
  bool owned_;
  bool gather_; // l_ holds an io::gather table
  io::write_mode opt_;
  // The stack wrote `written_` bytes for this waiter when room appeared (a handoff: a
  // write arriving between the wakeup and the resumption cannot take the room).
  bool done_ = false;
  bool closed_ = false; // local detach ended this still-pending TCP write
  std::size_t written_ = 0;
};

// What tcp_stream::changed gives to `co_await`. It holds the connection's number, not the stream.
class tcp_stream::change_awaiter {
public:
  change_awaiter(stack* owner, detail::handle_id id, io::cancel_token token) noexcept
      : s_(owner), id_(id), token_(token) {}
  change_awaiter(const change_awaiter&) = delete;
  ~change_awaiter();
  bool await_ready() const noexcept { return !open(); }
  bool await_suspend(std::coroutine_handle<> waiter) noexcept;
  bool await_resume() const noexcept { return !w_.canceled && open(); }

private:
  bool open() const noexcept; // the stream isn't closed
  stack* s_;
  detail::handle_id id_;
  io::cancel_token token_;
  wait_node w_{};
};
inline tcp_stream::change_awaiter tcp_stream::changed(io::cancel_token token) const noexcept {
  return {s_, id_, token};
}

static_assert(io::owned_write_stream<tcp_stream>);
static_assert(io::gather_write_stream<tcp_stream> && io::abortable_stream<tcp_stream>);
static_assert(io::receive_stream<tcp_stream>);

// Accepts the connections to one port of the stack's IPv4 address.
class tcp_listener {
public:
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  tcp_listener() noexcept = default;
  tcp_listener(tcp_listener&& o) noexcept : s_(std::exchange(o.s_, nullptr)), index_(o.index_) {}
  tcp_listener& operator=(tcp_listener&& o) noexcept {
    if (this != &o) {
      close();
      s_ = std::exchange(o.s_, nullptr);
      index_ = o.index_;
    }
    return *this;
  }
  ~tcp_listener() { close(); }

  class accept_awaiter {
  public:
    accept_awaiter(stack* s, std::uint32_t index, io::cancel_token t) noexcept
        : s_(s), index_(index), t_(t) {}
    accept_awaiter(const accept_awaiter&) = delete;
    ~accept_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::outcome<tcp_stream> await_resume(); // values: io::is_accept_outcome's

  private:
    io::outcome<tcp_stream> accepted() noexcept; // every code
    stack* s_;
    std::uint32_t index_;
    io::cancel_token t_;
    wait_node w_{};
  };
  accept_awaiter accept(io::cancel_token t = {}) noexcept { return {s_, index_, t}; }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  void close() noexcept;

private:
  friend class stack;
  friend class tcp6_listener;
  tcp_listener(stack* s, std::uint32_t index) noexcept : s_(s), index_(index) {}
  stack* s_ = nullptr;
  std::uint32_t index_ = 0;
};
static_assert(io::stream_listener<tcp_listener>);

// A connection seen with IPv6 endpoints: an IPv6 one, or an IPv4 one (from a tcp6_listener
// or tcp6_connect to a mapped address) reported with mapped addresses. Everything but the
// endpoints is the tcp_stream's.
class tcp6_stream {
public:
  using endpoint_type = io::ipv6_endpoint;
  using read_awaiter = tcp_stream::read_awaiter;
  using write_awaiter = tcp_stream::write_awaiter;
  tcp6_stream() noexcept = default;

  read_awaiter read(vtr::lease l, io::cancel_token t = {}) noexcept {
    return s_.read(std::move(l), t);
  }
  // As tcp_stream's.
  tcp_stream::wait_awaiter wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept {
    return s_.wait(beyond, stop);
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept { return s_.data(); }
  void consume(std::size_t bytes) noexcept { s_.consume(bytes); }
  [[nodiscard]] vtr::lease take(std::size_t bytes) noexcept { return s_.take(bytes); }
  write_awaiter write(vtr::lease l, io::cancel_token t = {},
                      io::write_mode o = io::write) noexcept {
    return s_.write(std::move(l), t, o);
  }
  template <tcp_watch W> // as tcp_stream's
  watched_awaiter<write_awaiter, W> write(vtr::lease bytes, io::cancel_token token,
                                          io::write_mode mode, W& watch) noexcept {
    return s_.write(std::move(bytes), token, mode, watch);
  }
  write_awaiter write_owned(vtr::lease l, io::cancel_token t = {},
                            io::write_mode o = io::write) noexcept {
    return s_.write_owned(std::move(l), t, o);
  }
  write_awaiter write_gather(vtr::lease l, io::cancel_token t = {},
                             io::write_mode o = io::write) noexcept {
    return s_.write_gather(std::move(l), t, o);
  }
  void shutdown_write() { s_.shutdown_write(); }
  void close() noexcept { s_.close(); }
  void abort() noexcept { s_.abort(); } // as tcp_stream::abort
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  [[nodiscard]] bool valid() const noexcept { return s_.valid(); }
  void set_nodelay(bool on) noexcept { s_.set_nodelay(on); }
  void set_quickack(bool on) noexcept { s_.set_quickack(on); }
  void set_keepalive(bool on) noexcept { s_.set_keepalive(on); }
  // Hop limit (TTL over IPv4) of its segments; 0: the default.
  void set_hop_limit(std::uint8_t hops) noexcept { s_.set_ttl(hops); }
  void mark_urgent() noexcept { s_.mark_urgent(); }
  [[nodiscard]] std::optional<std::size_t> urgent_offset() const noexcept {
    return s_.urgent_offset();
  }
  [[nodiscard]] std::optional<tcp_stream::marks> send_marks() const noexcept {
    return s_.send_marks();
  }
  [[nodiscard]] tcp_stream::change_awaiter changed(io::cancel_token token = {}) const noexcept {
    return s_.changed(token);
  }
  [[nodiscard]] stack* owner() const noexcept { return s_.owner(); }
  // The same connection as a tcp_stream (IPv4 endpoints, any() for an IPv6 one).
  [[nodiscard]] const tcp_stream& v4() const noexcept { return s_; }

private:
  friend class stack;
  friend class tcp6_listener;
  explicit tcp6_stream(tcp_stream s) noexcept : s_(std::move(s)) {}
  tcp_stream s_;
};
static_assert(io::owned_write_stream<tcp6_stream>);
static_assert(io::gather_write_stream<tcp6_stream> && io::abortable_stream<tcp6_stream>);
static_assert(io::receive_stream<tcp6_stream>);

// A dual-stack listener (`stack::tcp6_listen`): IPv6 connections and IPv4 ones on its port
// (the latter seen with mapped addresses). The port is taken from both families.
class tcp6_listener {
public:
  using stream_type = tcp6_stream;
  using endpoint_type = io::ipv6_endpoint;
  tcp6_listener() noexcept = default;

  class accept_awaiter {
  public:
    accept_awaiter(stack* s, std::uint32_t index, io::cancel_token t) noexcept : a_(s, index, t) {}
    bool await_ready() noexcept { return a_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return a_.await_suspend(h); }
    io::outcome<tcp6_stream> await_resume() {
      auto r = a_.await_resume();
      if (!r)
        return std::unexpected(r.error());
      return tcp6_stream(std::move(*r));
    }

  private:
    tcp_listener::accept_awaiter a_;
  };
  accept_awaiter accept(io::cancel_token t = {}) noexcept { return {l_.s_, l_.index_, t}; }
  // The unspecified address and the port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    const auto e = l_.local_endpoint();
    return e.port() ? io::ipv6_endpoint{io::ipv6_address{}, e.port()} : io::ipv6_endpoint{};
  }
  void close() noexcept { l_.close(); }

private:
  friend class stack;
  explicit tcp6_listener(tcp_listener l) noexcept : l_(std::move(l)) {}
  tcp_listener l_;
};
static_assert(io::stream_listener<tcp6_listener>);

} // namespace vtr::net
