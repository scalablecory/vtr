// Simulated byte streams (make_stream_pair): two connected ends with latency, chunked
// delivery and partial writes. `stream` throws its failures as concepts.hpp's byte_stream
// says (decision 0096); `legacy::stream` is the form from before it, every code a value,
// for callers not yet converted (devices.hpp's header comment). Hosted only.
#pragma once

#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/io/concepts.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/sim/backend.hpp>

namespace vtr::sim {

// Both ends of a stream pair share it.
struct stream_config {
  vtr::time::duration latency = vtr::time::microseconds(50); // from a write to the peer's read
  std::uint32_t max_chunk = 0; // split writes into chunks of at most this size (0: no)
  double partial_write = 0.0;  // probability that a write accepts only part
};

// The options of the writes an end accepted so far, for tests to assert on.
struct stream_option_counts {
  std::uint32_t none = 0, flush = 0, flush_and_shutdown_write = 0;
};

namespace detail {
struct stream_end;

// The slot_awaiter policies of a stream's operations, in the form from before decision
// 0096 (every code a value); raising_ops makes the converted form of each.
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
  // What a write needs: the end, the write's option, and the form.
  struct params_type {
    stream_end* end;
    io::write_option option;
    bool converted; // a write after the shutdown is closed (converted) or invalid_argument
  };
  static io::result<bool> submit(io_backend& b, table_type::slot& s, const params_type& p);
  static void cancel(io_backend&, table_type::slot&) {} // writes complete inline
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

// What both forms share, in devices.cpp.
std::pair<stream_end*, stream_end*> make_stream_ends(io_backend& b, stream_config cfg);
// Shuts writes down (EOF after the data written); false when `e` is closed.
bool shutdown_stream(stream_end* e);
// Shuts writes down, drops unread data and ends `e`'s pending reads with closed; null after.
void close_stream(io_backend* b, stream_end*& e) noexcept;
// Closes as close_stream does, but the peer gets a reset instead of EOF.
void abort_stream(io_backend* b, stream_end*& e) noexcept;
stream_option_counts stream_options(const stream_end* e, bool peer) noexcept;
} // namespace detail

// One end of a simulated byte stream: io::owned_write_stream, io::gather_write_stream and
// io::abortable_stream. Writes complete at once (copied to the peer, arriving after the
// latency); reads wait for data, EOF or close. `Throws` selects the form.
// Values and throws are concepts.hpp's byte_stream's: a read of a reset end and a write to
// a closed peer throw connection_failure (connection_reset); an operation pending at
// close() or started after it, and a write after the shutdown, throw state_conflict
// (closed). The legacy form returns those codes, with invalid_argument for the write after
// the shutdown.
template <bool Throws>
class basic_stream {
public:
  using read_ops =
      std::conditional_t<Throws, raising_ops<detail::stream_read_ops>, detail::stream_read_ops>;
  using write_ops =
      std::conditional_t<Throws, raising_ops<detail::stream_write_ops>, detail::stream_write_ops>;
  using owned_write_ops = std::conditional_t<Throws, raising_ops<detail::stream_owned_write_ops>,
                                             detail::stream_owned_write_ops>;
  using gather_write_ops = std::conditional_t<Throws, raising_ops<detail::stream_gather_write_ops>,
                                              detail::stream_gather_write_ops>;
  using option_counts = stream_option_counts;

  basic_stream() noexcept = default;
  // `backend` must outlive the stream; `end` is the backend's.
  basic_stream(io_backend& backend, detail::stream_end* end) noexcept : b_(&backend), e_(end) {}
  basic_stream(basic_stream&& other) noexcept
      : b_(other.b_), e_(std::exchange(other.e_, nullptr)) {}
  basic_stream& operator=(basic_stream&& other) noexcept {
    if (this != &other) {
      close();
      b_ = other.b_;
      e_ = std::exchange(other.e_, nullptr);
    }
    return *this;
  }
  ~basic_stream() { close(); }

  io::slot_awaiter<read_ops> read(vtr::lease buffer, io::cancel_token token = {}) {
    return {*b_, std::move(buffer), e_, token};
  }
  // The option (decision 0027) applies when the whole region is accepted: the stream does
  // not buffer, so flush is none; flush_and_shutdown_write delivers EOF after the data.
  io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token token = {},
                                    io::write_option option = io::write_option::none) {
    return {*b_, std::move(buffer), {e_, option, Throws}, token};
  }
  // io::owned_write_stream: the whole region is sent (never partly) and the lease released.
  io::slot_awaiter<owned_write_ops> write_owned(vtr::lease buffer, io::cancel_token token = {},
                                                io::write_option option = io::write_option::none) {
    return {*b_, std::move(buffer), {e_, option, Throws}, token};
  }
  // io::gather_write_stream: the table's unsent ranges, flattened and sent as one write
  // (partial writes as for write()).
  io::slot_awaiter<gather_write_ops>
  write_gather(vtr::lease buffer, io::cancel_token token = {},
               io::write_option option = io::write_option::none) {
    return {*b_, std::move(buffer), {e_, option, Throws}, token};
  }
  // Sends EOF after the data written so far. Repeating it is a no-op.
  // Throws (Throws only): state_conflict (closed) after close(). The legacy form returns
  // closed instead.
  auto shutdown_write() -> std::conditional_t<Throws, void, io::result<void>> {
    const bool open = detail::shutdown_stream(e_);
    if constexpr (Throws) {
      if (!open)
        vtr::raise<vtr::state_conflict>(io::error::closed);
    } else {
      if (!open)
        return std::unexpected(io::error::closed);
      return {};
    }
  }
  // Shuts writes down, drops unread data and ends this end's pending reads (state_conflict
  // (closed), or closed in the legacy form); the peer's later writes fail with
  // connection_reset.
  void close() noexcept { detail::close_stream(b_, e_); }
  // io::abortable_stream: closes as close() does, but the peer gets a reset instead of
  // EOF: after the data already written (the latency later), its reads fail with
  // connection_reset.
  void abort() noexcept { detail::abort_stream(b_, e_); }
  [[nodiscard]] option_counts write_options() const noexcept {
    return detail::stream_options(e_, false);
  }
  // The other end's, for a test that handed that end to the code under test.
  [[nodiscard]] option_counts peer_write_options() const noexcept {
    return detail::stream_options(e_, true);
  }

private:
  io_backend* b_ = nullptr;
  detail::stream_end* e_ = nullptr; // this end's state, owned by the backend; null once closed
};

using stream = basic_stream<true>;

// Two connected stream ends on `backend`.
inline std::pair<stream, stream> make_stream_pair(io_backend& backend, stream_config cfg = {}) {
  auto [x, y] = detail::make_stream_ends(backend, cfg);
  return {stream(backend, x), stream(backend, y)};
}

namespace legacy {
// The stream in the form from before decision 0096 (the header comment), with the names
// its callers use beside it.
using stream = basic_stream<false>;
using vtr::sim::stream_config;
using vtr::sim::stream_option_counts;
inline std::pair<stream, stream> make_stream_pair(io_backend& backend, stream_config cfg = {}) {
  auto [x, y] = detail::make_stream_ends(backend, cfg);
  return {stream(backend, x), stream(backend, y)};
}
} // namespace legacy

static_assert(io::converted_stream<stream>);
static_assert(io::owned_write_stream<stream>);
static_assert(io::gather_write_stream<stream>);
static_assert(io::abortable_stream<stream>);
static_assert(io::abortable_stream<legacy::stream> && !io::converted_stream<legacy::stream>);
static_assert(io::gather_write_stream<legacy::stream>);

} // namespace vtr::sim
