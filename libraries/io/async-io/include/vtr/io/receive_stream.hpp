// Receiving (decision 0297): wait for something new, look at it where it lies, say what was used.
//
//   co_await in.wait();                 // until something is there, or the end
//   const auto bytes = in.data();       // where it lies; no copy
//   in.consume(use(bytes));             // done with these: their room goes back
//
// A parser whose message isn't whole yet waits for more than it has looked at:
//
//   while (!(got = parse(in.data())).whole)
//     switch (co_await in.wait(in.data().size())) { ... }
//
// `receive_stream` is the concept, `arrival` what a wait says, and `read_by_lease` gives a
// stream that receives so the `read(lease)` of concepts.hpp's byte_stream. The rules are checked
// for every implementation by testing/receive_contract.hpp.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::io {

// What a wait(beyond) says.
enum class arrival : std::uint8_t {
  data,     // more than `beyond` bytes lie together in data()
  ended,    // the peer has ended its side, and no more than `beyond` are left in data()
  full,     // more than `beyond` never lie here: the layer takes no more until some are consumed
  canceled, // the token asked for the end of the wait; nothing is lost
};

// What receives: one reader at a time, in one coroutine after the other.
//
//  wait(beyond = 0, token = {}): completes when more than `beyond` unconsumed bytes lie
//    together, so the next data() shows more than `beyond`. At once when they are there,
//    whatever the token says. Bytes that lie in two buffers are joined then: a copy only for who
//    asks for more than one piece has. Who waits holds no buffer.
//    It says `ended` when the peer has ended its side and no more than `beyond` are left; those can
//    still be looked at, together. A reset that comes after that end changes nothing here; only
//    the writing side hears of it. It says `full` when the layer never takes more than `beyond`
//    bytes that nobody consumed (its window): to wait on would be for ever. It says so at once,
//    also when less lies here; who asks with what it has looked at is told when all is full.
//    `full` joins nothing: data() shows the piece that it showed before.
//    Canceling is local, and loses nothing: what comes in that moment is told, or stays.
//    Throws: connection_failure when the connection failed, or this side's stack ended it, and no
//    more than `beyond` are left, which stay in data() until they are consumed or the stream is
//    closed; state_conflict (closed) on a closed stream, and when it is closed meanwhile, also
//    after the wait was over and before its coroutine ran. What had come before a reset and no
//    wait had asked for may be lost with it: Windows drops it.
//    To read on, wait with data().size(). One who waits with a fixed number and consumes less
//    makes the layer join again and again.
//  data(): the first unconsumed bytes that lie together; none when there are none. What lies in
//    another buffer is the next piece, after these are consumed. The bytes stay there unchanged
//    until this reader's next consume(), take() or wait(), or the stream's close, whatever
//    arrives meanwhile, a reset too: also while the reader awaits something else.
//  consume(n): the first `n` bytes were used. Their memory goes back, and the peer may send as
//    many again: nothing else opens its window, no look and no wait. Panics when data() has fewer.
//  take(n): consumes the first `n` bytes and gives them away as a lease, without a copy. The
//    lease may outlive the stream, not the pool that the stream receives into. Panics as
//    consume() does, and for n = 0.
// wait(), consume() and take() end what data() gave before. Writes and reads don't mind each
// other. A stream moves only while nobody waits on it.
template <class S>
concept receive_stream =
    std::movable<S> && requires(S& s, const S& looked_at, std::size_t n, cancel_token stop) {
      { s.wait() } -> awaiter_of<arrival>;
      { s.wait(n) } -> awaiter_of<arrival>;
      { s.wait(n, stop) } -> awaiter_of<arrival>;
      { looked_at.data() } noexcept -> std::same_as<std::span<const std::byte>>;
      { s.consume(n) } noexcept -> std::same_as<void>;
      { s.take(n) } noexcept -> std::same_as<vtr::lease>;
    };

// Consumes all that has come, for who closes and will read no more: TCP resets a connection that
// is closed with bytes unread, and the peer may lose what was sent to it last. What comes later
// resets it still. Also while a wait is out, if the stream is closed next.
template <receive_stream S>
void drop_received(S& from) noexcept {
  for (auto piece = from.data(); !piece.empty(); piece = from.data())
    from.consume(piece.size());
}

// `S` with the read(lease) of a byte_stream, for a reader that isn't converted yet: it waits,
// copies as much as the lease has room for, and consumes that. While it waits the stream holds
// no buffer, but the reader's lies there. All else that `S` has is reached as before.
//
// Values and throws are byte_stream's; a throw gives the lease back. A read that is destroyed
// before it was resumed has taken nothing.
template <receive_stream S>
class read_by_lease : public S {
public:
  class read_awaiter;
  read_by_lease() = default;
  explicit read_by_lease(S below) noexcept : S(std::move(below)) {}

  read_awaiter read(vtr::lease room, cancel_token stop = {}) noexcept {
    return {*this, std::move(room), stop};
  }
};

// A read: S's wait, and the copy when it is over.
template <receive_stream S>
class read_by_lease<S>::read_awaiter {
  using wait_type = decltype(std::declval<S&>().wait(std::size_t{}, cancel_token{}));

public:
  read_awaiter(S& from, vtr::lease room, cancel_token stop) noexcept
      : from_(&from), room_(std::move(room)), wait_(from.wait(0, stop)) {}
  read_awaiter(const read_awaiter&) = delete;
  read_awaiter& operator=(const read_awaiter&) = delete;

  bool await_ready() {
    return room_.tailroom() == 0 || wait_.await_ready(); // no room: refused at once
  }
  auto await_suspend(std::coroutine_handle<> reader) { return wait_.await_suspend(reader); }
  completion<std::size_t> await_resume() {
    if (room_.tailroom() == 0) // a read of 0 bytes would look like the end of the stream
      vtr::raise<vtr::invalid_argument>(error::invalid_argument);
    if (wait_.await_resume() == arrival::canceled)
      return {std::unexpected(error::canceled), std::move(room_)};
    std::size_t taken = 0;
    while (room_.tailroom() != 0) {
      const std::span<const std::byte> piece = from_->data();
      const std::size_t n = std::min<std::size_t>(piece.size(), room_.tailroom());
      if (n == 0)
        break;
      std::memcpy(room_.append(n).data(), piece.data(), n);
      from_->consume(n);
      taken += n;
    }
    return {taken, std::move(room_)}; // 0: the end
  }

private:
  S* from_;
  vtr::lease room_;
  wait_type wait_;
};

} // namespace vtr::io
