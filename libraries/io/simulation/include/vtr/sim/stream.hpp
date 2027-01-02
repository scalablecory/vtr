// Simulated byte streams (make_stream_pair): two connected ends with latency, chunked
// delivery and partial writes. `stream` throws its failures as concepts.hpp's byte_stream
// says (decision 0096); `legacy::stream` is io::legacy_stream over it, every code a value,
// for callers not yet converted (until 13j's E9). Hosted only.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <utility>
#include <vtr/io/concepts.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/receive_stream.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/sim/backend.hpp>

namespace vtr::sim {

// A cable that streams run through (stream_config::through), for a test to pull out. While it
// is out nothing arrives at either end, and neither end is told: writes go on until the pipe
// is full, reads wait. Plugged in again, everything that was sent arrives, in its order. It
// does not model how long a real sender waits before it sends again, or gives up. It must
// outlive the streams and every event of the world.
class cable {
public:
  explicit cable(world& owner) noexcept : w_(&owner) {}
  cable(const cable&) = delete;
  cable& operator=(const cable&) = delete;

  void unplug() noexcept { wanted_out_ = out_ = true; }
  // What was held arrives in an event at the current time.
  void plug_in();
  // Whether something sent now arrives.
  [[nodiscard]] bool plugged_in() const noexcept { return !out_; }

  // For the simulated devices: a delivery that is due runs now, or is held.
  void carry(std::function<void()> delivery);

private:
  world* w_;
  bool out_ = false;        // deliveries are held
  bool wanted_out_ = false; // what the test asked for last: plug_in()'s event may be to come
  std::deque<std::function<void()>> held_; // the deliveries that were due while it was out
};

// Both ends of a stream pair share it.
struct stream_config {
  vtr::time::duration latency = vtr::time::microseconds(50); // from a write to the peer's read
  std::uint32_t max_chunk = 0; // split writes into chunks of at most this size (0: no)
  double partial_write = 0.0;  // probability that a write accepts only part
  // Bytes written in one direction that the other end has not read yet; at the limit a write
  // takes a part or waits until the other end reads. 0: no limit.
  std::uint32_t capacity = 0;
  cable* through = nullptr; // what both directions run through; null: nothing to pull out
  // Bytes written with io::more stay at the writer's end until a write without it, an end or
  // a full pipe lets them go, as io::more permits every stream. False: they go at once.
  bool holds_more = false;
};

// The modes of the writes an end accepted whole so far, for tests to assert on. A write with
// io::end counts under `ended` alone.
struct stream_mode_counts {
  std::uint32_t more = 0, write = 0, flush = 0, ended = 0;
};

namespace detail {
struct stream_end;

// The slot_awaiter policies of a stream's operations, every code in the slot's result;
// raising_ops makes the converted form of each, which the stream uses.
struct stream_read_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  using params_type = stream_end*;
  using result_type = io::completion<std::size_t>;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, stream_end* const& e);
  static void cancel(io_backend& b, table_type::slot& s);
  static result_type finish(io_backend& b, table_type::slot& s);
  static result_type fail(io::error e, vtr::lease&& buffer) {
    return {std::unexpected(e), std::move(buffer)};
  }
};
struct stream_write_ops : stream_read_ops {
  // What a write needs: the end and the write's mode.
  struct params_type {
    stream_end* end;
    io::write_mode mode;
  };
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend& b, table_type::slot& s); // of one that waits for room
  static io::result<bool> send(io_backend& b, table_type::slot& s, const params_type& p,
                               bool allow_partial);
  static io::result<bool> send(io_backend& b, table_type::slot& s, const params_type& p,
                               bool allow_partial, std::span<const std::byte> data);
};
struct stream_gather_write_ops : stream_write_ops {
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
};
struct stream_owned_write_ops : stream_write_ops {
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static result_type finish(io_backend& b, table_type::slot& s);
};

// A wait() that has to wait: its slot holds no buffer, and its result says whether it was
// canceled.
struct stream_wait_ops {
  using backend_type = io_backend;
  using table_type = io_backend::table_type;
  struct params_type {
    stream_end* end;
    std::size_t beyond;
  };
  using result_type = bool;
  static table_type& table(io_backend& b) noexcept { return b.table(); }
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend& b, table_type::slot& s);
  static bool finish(io_backend&, table_type::slot& s) noexcept { return s.result != 0; }
  static bool fail(io::error, vtr::lease&&) noexcept { return true; }
};
// Whether a wait for more than `beyond` bytes is over, other than by being canceled.
bool settled(const stream_end* e, std::size_t beyond) noexcept;
// What it says then, with what arrived joined as far as it asks; `canceled` when it isn't over.
// Throws: as io::receive_stream's wait.
io::arrival wait_says(stream_end* e, std::size_t beyond);
// The stream's data(), consume() and take().
std::span<const std::byte> first_arrived(const stream_end* e) noexcept;
void consume_arrived(stream_end* e, std::size_t count) noexcept;
vtr::lease take_arrived(stream_end* e, std::size_t count) noexcept;

// What stream::wait() gives. It looks again when its coroutine goes on, so what came in the
// moment of a cancel is told.
class wait_awaiter : io::slot_awaiter<stream_wait_ops> {
  using base = io::slot_awaiter<stream_wait_ops>;

public:
  wait_awaiter(io_backend* b, stream_end* e, std::size_t beyond, io::cancel_token stop) noexcept
      : base(*b, {}, {e, beyond}, stop), end_(e), beyond_(beyond) {}
  bool await_ready() noexcept { return settled(end_, beyond_) || base::await_ready(); }
  using base::await_suspend;
  io::arrival await_resume() {
    (void)base::await_resume();
    return wait_says(end_, beyond_);
  }

private:
  stream_end* end_;
  std::size_t beyond_;
};

// The stream's bodies, in devices.cpp.
std::pair<stream_end*, stream_end*> make_stream_ends(io_backend& b, stream_config cfg);
// Shuts writes down (EOF after the data written); false when `e` is closed.
bool shutdown_stream(stream_end* e);
// Shuts writes down, drops unread data and ends `e`'s pending reads with closed; null after.
void close_stream(io_backend* b, stream_end*& e) noexcept;
// Closes as close_stream does, but the peer gets a reset instead of EOF.
void abort_stream(io_backend* b, stream_end*& e) noexcept;
// A stream's close() and destruction: panics when it breaks the promise of an io::more.
void drop_stream(io_backend* b, stream_end*& e) noexcept;
// A write is made whose token asks it to stop: its caller need not keep the promise.
void note_stop(stream_end* e) noexcept;
stream_mode_counts stream_modes(const stream_end* e, bool peer) noexcept;
} // namespace detail

// One end of a simulated byte stream: io::owned_write_stream, io::gather_write_stream and
// io::abortable_stream. Writes complete at once (copied to the peer, arriving after the
// latency), or with a stream_config::capacity when the peer has read enough for them; reads
// wait for data, EOF or close.
// Values and throws are concepts.hpp's byte_stream's: a read of a reset end and a write to
// a closed peer throw connection_failure (connection_reset); an operation pending at
// close() or started after it, and a write after the shutdown, throw state_conflict
// (closed).
// Bytes written with io::more promise a write without it, or an end (concepts.hpp). A stream
// closed or destroyed before that panics and says how many there were, and in a world where
// nothing can happen any more they stand among what waits (world::who_waits). Nothing is owed
// after abort(), a write that was stopped, or the loss of the other end, nor by a stream that
// goes while a write waits for room or because of an exception. A program that stops between
// two writes calls abort().
class stream {
public:
  using read_ops = raising_ops<detail::stream_read_ops>;
  using write_ops = raising_ops<detail::stream_write_ops>;
  using owned_write_ops = raising_ops<detail::stream_owned_write_ops>;
  using gather_write_ops = raising_ops<detail::stream_gather_write_ops>;
  using mode_counts = stream_mode_counts;

  stream() noexcept = default;
  // `backend` must outlive the stream; `end` is the backend's.
  stream(io_backend& backend, detail::stream_end* end) noexcept : b_(&backend), e_(end) {}
  stream(stream&& other) noexcept : b_(other.b_), e_(std::exchange(other.e_, nullptr)) {}
  stream& operator=(stream&& other) noexcept {
    if (this != &other) {
      detail::drop_stream(b_, e_);
      b_ = other.b_;
      e_ = std::exchange(other.e_, nullptr);
    }
    return *this;
  }
  ~stream() { detail::drop_stream(b_, e_); }

  io::slot_awaiter<read_ops> read(vtr::lease buffer, io::cancel_token token = {}) {
    return {*b_, std::move(buffer), e_, token};
  }
  // io::receive_stream, over the same bytes as read(). Every delivery is a piece of its own, and
  // what was consumed is overwritten. A lease of take() goes back before the backend does.
  detail::wait_awaiter wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept {
    return {b_, e_, beyond, stop};
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept {
    return detail::first_arrived(e_);
  }
  void consume(std::size_t count) noexcept { detail::consume_arrived(e_, count); }
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept {
    return detail::take_arrived(e_, count);
  }
  // The mode applies when the whole region is accepted. io::flush and io::write do the same;
  // io::more too, but with stream_config::holds_more. io::end delivers EOF after the data.
  io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token token = {},
                                    io::write_mode mode = io::write) {
    return {*b_, std::move(buffer), to_write(mode, token), token};
  }
  // io::owned_write_stream: the whole region is sent (never partly) and the lease released.
  io::slot_awaiter<owned_write_ops> write_owned(vtr::lease buffer, io::cancel_token token = {},
                                                io::write_mode mode = io::write) {
    return {*b_, std::move(buffer), to_write(mode, token), token};
  }
  // io::gather_write_stream: the table's unsent ranges, flattened and sent as one write
  // (partial writes as for write()).
  io::slot_awaiter<gather_write_ops> write_gather(vtr::lease buffer, io::cancel_token token = {},
                                                  io::write_mode mode = io::write) {
    return {*b_, std::move(buffer), to_write(mode, token), token};
  }
  // Sends EOF after the data written so far. Repeating it is a no-op.
  // Throws: state_conflict (closed) after close().
  void shutdown_write() {
    if (!detail::shutdown_stream(e_))
      vtr::raise<vtr::state_conflict>(io::error::closed);
  }
  // Shuts writes down, drops unread data and ends this end's pending reads (state_conflict
  // (closed)); the peer's later writes fail with connection_reset. Panics when bytes written
  // with io::more still wait for what they promise (above).
  void close() noexcept { detail::drop_stream(b_, e_); }
  // io::abortable_stream: closes as close() does, but the peer gets a reset instead of
  // EOF: after the data already written (the latency later), its reads fail with
  // connection_reset.
  void abort() noexcept { detail::abort_stream(b_, e_); }
  [[nodiscard]] mode_counts write_modes() const noexcept { return detail::stream_modes(e_, false); }
  // The other end's, for a test that handed that end to the code under test.
  [[nodiscard]] mode_counts peer_write_modes() const noexcept {
    return detail::stream_modes(e_, true);
  }

private:
  detail::stream_write_ops::params_type to_write(io::write_mode mode,
                                                 const io::cancel_token& token) noexcept {
    if (token.requested())
      detail::note_stop(e_);
    return {e_, mode};
  }

  io_backend* b_ = nullptr;
  detail::stream_end* e_ = nullptr; // this end's state, owned by the backend; null once closed
};

// Two connected stream ends on `backend`.
inline std::pair<stream, stream> make_stream_pair(io_backend& backend, stream_config cfg = {}) {
  auto [x, y] = detail::make_stream_ends(backend, cfg);
  return {stream(backend, x), stream(backend, y)};
}

namespace legacy {
// The stream in the old form (io::legacy_stream: every code a value), with the names its
// callers use beside it.
using stream = io::legacy_stream<sim::stream>;
using vtr::sim::stream_config;
using vtr::sim::stream_mode_counts;
inline std::pair<stream, stream> make_stream_pair(io_backend& backend, stream_config cfg = {}) {
  auto [x, y] = sim::make_stream_pair(backend, cfg);
  return {stream(std::move(x)), stream(std::move(y))};
}
} // namespace legacy

static_assert(io::converted_stream<stream>);
static_assert(io::owned_write_stream<stream>);
static_assert(io::gather_write_stream<stream>);
static_assert(io::abortable_stream<stream>);
static_assert(io::receive_stream<stream>);
static_assert(io::abortable_stream<legacy::stream> && !io::converted_stream<legacy::stream>);
static_assert(io::gather_write_stream<legacy::stream>);

} // namespace vtr::sim
