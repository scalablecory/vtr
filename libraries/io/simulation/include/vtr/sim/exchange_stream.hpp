// Simulated streams under decision 0054's contract (vtr/io/stream.hpp): two connected ends
// (make_exchange_pair) that receive into buffers of their own source, queue them for the
// reader, and send straight from the writer's lent bytes. Modelled on the native stack: a
// write's bytes are copied into the peer's receive buffers when they arrive, a latency
// after the write was issued, and the write completes then (the peer's acknowledgement),
// so the bytes are read after the call returned and never after the completion. Hosted
// only.
//
// Flow control: an end queues at most `receive_buffers` received buffers; while its queue
// is full, or its source is empty, the peer's writes wait (an empty source is retried a
// latency later, counted in `stats().no_buffer`). A reader that stops reading therefore
// stops the writer.
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/stream.hpp>
#include <vtr/io/stream_ops.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/backend.hpp>

namespace vtr::sim {

// Both ends of an exchange pair share it.
struct exchange_config {
  vtr::time::duration latency = vtr::time::microseconds(50); // from a write to its arrival
  // Received buffers hold at most this many bytes of one write, a random size up to it
  // (0: as many as a buffer holds), so readers see writes cut at random places.
  std::uint32_t max_chunk = 0;
  std::uint32_t receive_buffers = 8; // the receive queue's bound, in buffers (at least 1)
  std::uint32_t headroom = 0;        // headroom of each received buffer

  // Refuses a negative latency and an empty receive queue (make_exchange_pair asserts it,
  // and that each pool's buffers are larger than the headroom).
  [[nodiscard]] bool valid() const noexcept {
    return latency >= vtr::time::duration::zero() && receive_buffers >= 1;
  }
};

// What one end counted.
struct exchange_stats {
  std::uint64_t buffers_received = 0; // buffers queued for the reader
  std::uint64_t queue_full = 0;       // deliveries that waited for the reader
  std::uint64_t no_buffer = 0;        // deliveries that found the source empty
};

namespace detail {
struct exchange_end;

// The operation policies (vtr/io/stream_ops.hpp), bodies in exchange_stream.cpp.
struct exchange_read_ops {
  using stream_type = exchange_end;
  // Panics when another read is outstanding.
  static void issue(exchange_end& e, io::lease_read& op);
  static void cancel(exchange_end& e, io::lease_read& op) noexcept;
};
struct exchange_write_ops {
  using stream_type = exchange_end;
  static void issue(exchange_end& e, io::lent_write& op);
  static void cancel(exchange_end& e, io::lent_write& op) noexcept;
};

std::pair<exchange_end*, exchange_end*> make_exchange_ends(io_backend& backend,
                                                           vtr::buffer_pool& first_pool,
                                                           vtr::buffer_pool& second_pool,
                                                           exchange_config cfg);
vtr::buffer_pool& exchange_buffers(exchange_end& e) noexcept;
exchange_stats exchange_counts(const exchange_end* e) noexcept;
// Ends the end's operations with closed and drops its queue; the peer reads EOF after what
// was already sent (with `reset`, connection_reset instead). Later operations on the end
// throw state_conflict (closed); a second close does nothing. Null: nothing.
void close_exchange(exchange_end* e, bool reset) noexcept;
} // namespace detail

// One end of a simulated stream: io::stream and io::abortable. Values and throws are
// stream.hpp's: a write the peer can no longer receive (it closed) throws
// connection_failure (connection_reset); a read after the peer's abort() throws the same
// once the data before it is read.
class exchange_stream {
public:
  using read_awaiter = io::read_awaiter<detail::exchange_read_ops>;
  using write_awaiter = io::write_awaiter<detail::exchange_write_ops>;

  exchange_stream() noexcept = default;
  // `end` is the backend's, which must outlive the stream.
  explicit exchange_stream(detail::exchange_end* end) noexcept : e_(end) {}
  exchange_stream(exchange_stream&& other) noexcept : e_(std::exchange(other.e_, nullptr)) {}
  exchange_stream& operator=(exchange_stream&& other) noexcept {
    if (this != &other) {
      close();
      e_ = std::exchange(other.e_, nullptr);
    }
    return *this;
  }
  ~exchange_stream() { close(); }

  // Panics on a moved-from stream: there is no state to issue on.
  read_awaiter read(io::cancel_token token = {}) { return {end(), token}; }
  write_awaiter write(std::span<const std::byte> bytes,
                      io::write_option option = io::write_option::none,
                      io::cancel_token token = {}) {
    return {end(), bytes, option, token};
  }
  // The source this end receives into (and the one writes are best sent from).
  vtr::buffer_pool& buffers() noexcept { return detail::exchange_buffers(end()); }
  void close() noexcept { detail::close_exchange(e_, false); }
  void abort() noexcept { detail::close_exchange(e_, true); }
  [[nodiscard]] exchange_stats stats() const noexcept { return detail::exchange_counts(e_); }

private:
  detail::exchange_end& end() const noexcept {
    VTR_ASSERT(e_ != nullptr);
    return *e_;
  }
  detail::exchange_end* e_ = nullptr; // the backend's state; null once moved from
};

// Two connected ends on `backend`; the first receives into `first_pool`, the second into
// `second_pool`. The pools must outlive the ends' leases.
inline std::pair<exchange_stream, exchange_stream> make_exchange_pair(io_backend& backend,
                                                                      vtr::buffer_pool& first_pool,
                                                                      vtr::buffer_pool& second_pool,
                                                                      exchange_config cfg = {}) {
  auto [x, y] = detail::make_exchange_ends(backend, first_pool, second_pool, cfg);
  return {exchange_stream(x), exchange_stream(y)};
}

static_assert(io::stream<exchange_stream>);
static_assert(io::abortable<exchange_stream>);

} // namespace vtr::sim
