// A Windows TCP connection over Registered I/O that receives by wait, look and consume
// (io::receive_stream, decision 0297). It is made as stream.hpp's tcp_stream is, and writes as
// that does.
//
// Windows fails a receive of zero bytes here, so a small piece of registered memory lies with it
// while somebody waits (receive_options::slot_bytes), and nothing while nobody does. What arrives
// in it is a piece as it lies there, without a copy: a small request needs no more. After a
// receive that filled it the next one goes into one of the engine's buffers. Once half of
// engine_options::locked_bytes is registered, only if Windows says that more is there already;
// else into a slot again, since a peer may be silent after just so much.
//
// A wait for more than a first piece has moves that piece into a block of pages, which is not
// registered, and what comes goes behind it, by a copy. A short rest in front of a full buffer is
// moved before it. So a stream whose peer is silent holds one slot, whatever came before; or one
// buffer when what came last filled its memory and half of the limit is free. (Past the half too
// when the peer sent bytes twice, which Windows counts twice, or some were read before adopt().)
// What lies here is at most the stream's `most_unread`; the rest stays in the socket's buffer,
// whose window Windows moves by what it gives out. `full` says that `beyond` is as many or more.
//
// Windows cannot take a receive back. One whose wait was canceled or destroyed stays, and what it
// brings is the next wait's.
//
// Each stream is promised its slot when it is made, and refused when engine_options::locked_bytes
// leaves none: so quiet connections never keep another from hearing its peer. Leases of take()
// are beside that promise. Where a program keeps so many that no slot is left, a wait takes one
// of the engine's buffers, and without one it stands in line for the first memory that comes back.
// There it has no receive with Windows, so it hears nothing, an end or a reset neither.
//
// The engine outlives the stream and every lease of take().
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/receive_wait.hpp>
#include <vtr/rio/stream.hpp>

namespace vtr::rio {

// How a receiving stream uses its engine.
struct receive_options {
  std::uint32_t sends = 2; // as stream_options'
  // The bytes that lie with Windows while nothing comes, above 0; what each piece keeps in front
  // is added, and all of it rounded up to buffer_pool::alignment.
  std::uint32_t slot_bytes = 256;
  // What lies unread in our memory at most: a wait for a larger message says `full`.
  std::uint32_t most_unread = 1024 * 1024;
};

namespace detail {
struct receive_state;
// Value: no_buffer_space. Throws: as tcp_receive_stream::adopt.
io::outcome<receive_state*> open_receive(engine& on, iocp::native_socket socket,
                                         const receive_options& options);
stream_state& as_stream(receive_state& state) noexcept;
io::receiving* receiving_of(receive_state* state) noexcept;
void close_receive(receive_state* state, bool reset) noexcept;
void release_receive(receive_state* state) noexcept;
} // namespace detail

// The stream (the header comment). Movable: a handle to the state its operations use.
template <io::endpoint E>
class basic_tcp_receive_stream {
public:
  using endpoint_type = E;
  using write_awaiter = io::write_awaiter<detail::stream_write_ops>;

  basic_tcp_receive_stream() noexcept = default;
  // As basic_tcp_stream::adopt; invalid_argument also for a slot as large as a buffer, for an
  // engine whose buffers have no room behind a piece's head, and for a most_unread of 0 or more
  // than io::received_pieces::largest.
  static io::outcome<basic_tcp_receive_stream> adopt(engine& on, iocp::basic_tcp_stream<E>&& from,
                                                     const receive_options& options = {}) {
    auto made = detail::open_receive(on, from.socket(), options);
    if (!made)
      return std::unexpected(made.error());
    detail::own_socket(detail::as_stream(**made), from.release());
    basic_tcp_receive_stream stream;
    stream.state_ = *made;
    return stream;
  }
  basic_tcp_receive_stream(basic_tcp_receive_stream&& other) noexcept
      : state_(std::exchange(other.state_, nullptr)) {}
  basic_tcp_receive_stream& operator=(basic_tcp_receive_stream&& other) noexcept {
    if (this != &other) {
      detail::release_receive(state_);
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  ~basic_tcp_receive_stream() { detail::release_receive(state_); }

  // io::receive_stream.
  [[nodiscard]] io::receive_wait wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept {
    return {detail::receiving_of(state_), beyond, stop};
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept {
    const io::receiving* const from = detail::receiving_of(state_);
    return from == nullptr ? std::span<const std::byte>{} : from->pieces.first();
  }
  void consume(std::size_t count) noexcept {
    VTR_ASSERT(state_ != nullptr);
    detail::receiving_of(state_)->pieces.consume(count);
  }
  // The lease holds its whole slot, buffer or block, also for one byte.
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept {
    VTR_ASSERT(state_ != nullptr);
    return detail::receiving_of(state_)->pieces.take(count);
  }

  // basic_tcp_stream's.
  write_awaiter write(std::span<const std::byte> bytes, io::write_mode mode = io::write,
                      io::cancel_token token = {}) {
    return {stream(), bytes, mode, token};
  }
  vtr::buffer_pool& buffers() noexcept { return detail::stream_buffers(stream()); }
  void close() noexcept { detail::close_receive(state_, false); }
  void abort() noexcept { detail::close_receive(state_, true); }
  [[nodiscard]] iocp::native_socket socket() const noexcept {
    return state_ == nullptr ? iocp::no_socket : detail::stream_socket(&stream());
  }

private:
  detail::stream_state& stream() const noexcept {
    VTR_ASSERT(state_ != nullptr);
    return detail::as_stream(*state_);
  }
  detail::receive_state* state_ = nullptr; // freed by the engine once Windows is done with it
};
using tcp_receive_stream = basic_tcp_receive_stream<io::ipv4_endpoint>;
using tcp6_receive_stream = basic_tcp_receive_stream<io::ipv6_endpoint>;
static_assert(io::receive_stream<tcp_receive_stream>);

} // namespace vtr::rio
