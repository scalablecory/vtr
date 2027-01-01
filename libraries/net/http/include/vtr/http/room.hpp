// A response's room (decision 0294): a buffer that the response lends to who writes it. Slices
// of it are filled in any order, and the order in which they are written is that of the body:
//
//   auto buf = co_await out.send_room();
//   if (!buf)
//     co_return;                           // the response has ended or failed
//   fill(buf.slice(6, 6), "first ");
//   fill(buf.slice(0, 6), "second");
//   out.write(buf.slice(6, 6), io::more);
//   out.write(buf.slice(0, 6), io::flush); // the client reads "first second"
//   buf.consume(12);                       // the next slice counts from behind these
//
// `write` takes the slice and never waits. `send_room` waits while four buffers of the response
// are on their way to a client that is slow. Several coroutines may fill, write and flush at the
// same time. A response without a body (HEAD, 204, 304) takes a buffer's worth, sends its head,
// and then gives empty rooms, so a page without an end finds one.
//
// Who has rooms: a streaming handler whose signature asks for them, over HTTP/1.1 and HTTP/2, and
// not over HTTP/3 yet.
//
//   vtr::task<void> stream(const http::request_head& request, auto& body,
//                          http::room_stream auto& out);  // this one has them
//   vtr::task<void> stream(const http::request_head& request, auto& body,
//                          http::plain_stream auto& out); // beside it, for the other versions
//
// Its server keeps what rooms need for each stream, about 80 bytes; a handler that takes any
// `auto& out` pays nothing and has none. One function for every version, which asks `if constexpr
// (http::room_stream<Out>)` in its body, looks from outside like one that never asks. It says
// `static constexpr bool takes_rooms = true;` beside it, and the question doesn't compile
// without that.
//
// What stops the program (a panic, in every build), at the line that does it: a slice of bytes
// that are written already and not consumed, a second write of the same bytes, a slice or a
// consume() past the end. The first two are found while the written bytes lie in at most four
// stretches; with more, some of them are forgotten, and nothing that is right is ever stopped.
// What nothing stops: writing more than was filled. The client then gets what the buffer held
// before, perhaps another client's answer, so cut the slice to what was filled:
// `out.write(std::move(line).first(n))`. A Debug build (VTR_DEBUG_FILL) fills a new room with a
// pattern made from the buffer's address, and panics when a slice that is written ends in eight
// bytes of it, or when a slice is changed after its write.
//
// A room, a slice and a lease of one may outlive the response: each then belongs to nobody, and
// gives its buffer back when it goes. All of them stay on the connection's core.
//
// Asking for the room after the event that it is for, and not before, keeps an idle response from
// holding a buffer.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/write_mode.hpp>

namespace vtr::alloc {
struct page_supply;
} // namespace vtr::alloc

namespace vtr::http {

struct request_head;

namespace detail {

// Stand-ins for a response, to ask what a handler's signature takes. The second is neither kind,
// so only a handler that takes any `auto& out` takes it.
struct roomy_out {
  static consteval bool gives_rooms() noexcept { return true; }
};
struct any_out {};

template <class Handler, class Body, class Out>
concept streams_into = requires(Handler& h, const request_head& head, Body& body, Out& out) {
  h.stream(head, body, out);
};

template <class Handler, class Body>
consteval bool asks_for_rooms() noexcept {
  if constexpr (requires { Handler::takes_rooms; })
    return Handler::takes_rooms;
  else
    return streams_into<Handler, Body, roomy_out> && !streams_into<Handler, Body, any_out>;
}

} // namespace detail

// A response that gives rooms (the header comment), or a reference to one (`decltype(out)`).
template <class Out>
concept room_stream = requires { requires std::remove_cvref_t<Out>::gives_rooms(); };

// A response that gives none: for the second of two `stream` functions.
template <class Out>
concept plain_stream =
    !room_stream<Out> && !std::same_as<std::remove_cvref_t<Out>, detail::any_out>;

// A streaming handler that asks for rooms, by its signature or by `takes_rooms`. `Body` is its
// server's body reader.
template <class Handler, class Body>
concept room_handler = detail::asks_for_rooms<Handler, Body>();

namespace detail {

class room_list;

// At the front of a room's buffer: who holds it, and which of its bytes are written.
struct room_block {
  // The most stretches of written bytes that are known. Those that touch are one. When there is
  // one more the shortest is forgotten: a second write of its bytes is then not found, and
  // bytes that nobody wrote never count as written.
  static constexpr std::uint32_t most_stretches = 4;
  struct stretch {
    std::uint32_t from, to;
  };

  std::uint32_t holders = 1;    // the room, its slices, their leases, the pieces to send
  std::uint32_t pieces = 0;     // of the holders, the pieces to send
  std::uint32_t stretches = 0;  // of `written`, from the front to the back
  std::uint32_t size = 0;       // bytes behind this block
  room_list* of = nullptr;      // whose room it is; null once that has ended
  room_block* next = nullptr;   // of the same response
  room_block* before = nullptr; // likewise
  vtr::lease::raw buffer{};
  stretch written[most_stretches];

  [[nodiscard]] std::byte* data() noexcept { return reinterpret_cast<std::byte*>(this + 1); }
  [[nodiscard]] bool is_written(std::uint32_t from, std::uint32_t to) const noexcept;
  void mark(std::uint32_t from, std::uint32_t to) noexcept;
  // Forgets the stretches that lie in front of `from`.
  void forget(std::uint32_t from) noexcept;
  // One holder less; the last gives the buffer back.
  void drop() noexcept;
};

} // namespace detail

// A part of a room, to be filled and written (the top of this file). Moved, not copied.
class slice {
public:
  slice(slice&& other) noexcept
      : block_(std::exchange(other.block_, nullptr)), from_(other.from_), size_(other.size_),
        lent_(other.lent_) {}
  slice& operator=(slice&& other) noexcept {
    std::swap(block_, other.block_);
    std::swap(from_, other.from_);
    std::swap(size_, other.size_);
    std::swap(lent_, other.lent_);
    return *this;
  }
  ~slice() {
    if (block_ != nullptr)
      block_->drop();
  }

  // Where to write. Not after the slice has been written.
  [[nodiscard]] std::span<std::byte> bytes() const noexcept {
    return block_ == nullptr ? std::span<std::byte>{}
                             : std::span<std::byte>(block_->data() + from_, size_);
  }
  // NOLINTNEXTLINE(google-explicit-constructor): what fills takes a span
  operator std::span<std::byte>() const noexcept { return bytes(); }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }

  // The first `count` bytes, those that were filled; panics when it has fewer.
  [[nodiscard]] slice first(std::size_t count) && noexcept {
    if (count > size_)
      vtr::panic("http::slice: first() of more bytes than it has");
    size_ = static_cast<std::uint32_t>(count);
    return std::move(*this);
  }

  // The slice's memory for a read that owns its buffer: an empty lease of size() bytes, which
  // the read fills. The buffer stays until the lease goes, whatever becomes of the response.
  // While one is out the response is not whole: finish() then fails it.
  [[nodiscard]] vtr::lease lease() noexcept;

private:
  friend class room;
  friend class detail::room_list;
  slice(detail::room_block* block, std::uint32_t from, std::uint32_t size) noexcept
      : block_(block), from_(from), size_(size) {
    ++block->holders;
  }
  detail::room_block* block_; // null once moved from
  std::uint32_t from_, size_;
  bool lent_ = false; // lease() was called: somebody else fills it
};

// A buffer that a response lends (the top of this file). Empty when default constructed, and when
// the response has ended or failed. Moved, not copied.
class room {
public:
  room() noexcept = default;
  room(room&& other) noexcept
      : block_(std::exchange(other.block_, nullptr)), from_(std::exchange(other.from_, 0)) {}
  room& operator=(room&& other) noexcept {
    room old(std::move(*this));
    block_ = std::exchange(other.block_, nullptr);
    from_ = std::exchange(other.from_, 0);
    return *this;
  }
  ~room() {
    if (block_ != nullptr)
      block_->drop();
  }

  [[nodiscard]] explicit operator bool() const noexcept { return block_ != nullptr; }
  // Bytes not consumed.
  [[nodiscard]] std::size_t size() const noexcept {
    return block_ == nullptr ? 0 : block_->size - from_;
  }

  // `count` bytes, `at` bytes behind what is consumed. Panics when they go past the end, or when
  // one of them is written already.
  [[nodiscard]] http::slice slice(std::size_t at, std::size_t count) noexcept;
  // The first `count` bytes are done with. It says nothing of when they are sent.
  void consume(std::size_t count) noexcept;

private:
  friend class detail::room_list;
  explicit room(detail::room_block* block) noexcept : block_(block) {}
  detail::room_block* block_ = nullptr;
  std::uint32_t from_ = 0;
};

namespace detail {

// What a room_waiter waits for.
enum class room_line : std::uint8_t {
  room, // in send_room(): called one by one, each when a buffer was sent
  going // in flush(): all are called when what is written goes (room_list::going)
};

// Who waits for one of these, in line. The list's end calls both lines. For a server only.
class room_waiter {
public:
  explicit room_waiter(room_list& list, room_line line = room_line::room) noexcept;
  room_waiter(const room_waiter&) = delete;
  // Leaves the line. One that was called for a room then calls the next, whether it still
  // takes a room or its coroutine was destroyed: a turn is never lost.
  ~room_waiter();
  [[nodiscard]] bool called() const noexcept { return called_; }
  // One that was called finds that it has to wait still: back to the line's front.
  void again() noexcept;
  io::cancel_source* source = nullptr; // what ends its wait, while it waits

private:
  friend class room_list;
  room_list* list_;
  room_line line_;
  room_waiter* next_ = nullptr;
  bool called_ = false;
};

// What of a response's body is written in slices and not yet given to the layer below, in the
// order of the writes, and the rooms that it has lent. For a server, which keeps one in the
// stream's own record: it stays when the handler's frame goes. Its table grows in the
// connection's memory. It does not move while it has a room or a piece.
class room_list {
public:
  // Buffers with a piece in here, or under the send below, from which send_room() waits.
  static constexpr std::uint32_t most_held = 4;

  room_list() noexcept = default;
  // Empties this one; `other` is always an empty one (a slot that is cleared).
  room_list& operator=(room_list&& other) noexcept;
  ~room_list() { clear(); }

  // Where its table comes from, which outlives it. Before the first room.
  void open(alloc::page_supply* memory) noexcept { memory_ = memory; }

  // A room in `buffer`; an empty one when the buffer is too small to be one.
  [[nodiscard]] room lend(vtr::lease buffer) noexcept;
  // Whether send_room() need not wait.
  [[nodiscard]] bool has_room() const noexcept { return for_room_ == nullptr && !full(); }
  [[nodiscard]] bool full() const noexcept { return held_ >= most_held; }
  // Buffers on their way: with a piece in here, or taken and not yet let go.
  [[nodiscard]] std::uint32_t held() const noexcept { return held_; }
  // Whether any of its buffers is out: in somebody's hand, or on its way.
  [[nodiscard]] bool lends() const noexcept { return blocks_ != nullptr; }
  // How many buffers were sent so far, modulo 2^32: who waits in line sees that the client reads.
  [[nodiscard]] std::uint32_t sent() const noexcept { return sent_; }

  // Marks the slice's bytes as written; false when its response has ended. Panics when it is
  // another response's, was moved from, or has bytes that are written already.
  [[nodiscard]] bool claim(slice& piece) noexcept;
  // Puts a claimed slice at the end; false when its memory refuses.
  [[nodiscard]] bool add(slice piece, io::write_level level) noexcept;
  // In place of add() where the response has no body: the slice is let go, and the list is due
  // as if it held the `written` bytes that came so far.
  void pass_over(slice piece, io::write_level level, std::uint64_t written) noexcept;

  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }
  // Whether what is in here has been asked to go: by a level, or for being a buffer's worth.
  [[nodiscard]] bool due() const noexcept { return due_; }
  void ask() noexcept { due_ = true; }
  // The layer below knows of all that is in here: not due, and who flushes is called.
  void going() noexcept {
    due_ = false;
    look_again();
  }
  // Who flushes is called, and what is in here stays as due as it was.
  void look_again() noexcept;
  // Calls the next in line for a room though no buffer was sent: for a server whose reason to let
  // it wait has gone.
  void call_next() noexcept;
  // The oldest piece, now the caller's: its buffer is held until the lease goes.
  [[nodiscard]] vtr::lease take() noexcept;

  // Leases of slices that are out: reads into this response.
  [[nodiscard]] std::uint32_t reads() const noexcept { return reads_; }

  // The response takes nothing more, and what is in here is not sent. Who waits is called.
  void close() noexcept;
  [[nodiscard]] bool closed() const noexcept { return closed_; }
  // The same where the whole connection has ended: nobody is left to wait for.
  void abandon() noexcept {
    close();
    abandoned_ = true;
  }
  [[nodiscard]] bool abandoned() const noexcept { return abandoned_; }

private:
  friend class room_waiter;
  friend class http::slice;
  friend struct room_block;
  struct piece;
  [[nodiscard]] bool grow() noexcept;
  [[nodiscard]] room_waiter*& line(room_line which) noexcept {
    return which == room_line::room ? for_room_ : for_going_;
  }
  static void call_first(room_waiter*& line) noexcept;
  void sent_one() noexcept; // the last piece of a buffer went
  void disown() noexcept;   // rooms, slices and leases that are still out belong to nobody
  void clear() noexcept;

  alloc::page_supply* memory_ = nullptr;
  piece* table_ = nullptr; // a ring of `places_`, `count_` of them used from `first_`
  std::uint32_t places_ = 0, first_ = 0, count_ = 0;
  std::uint32_t held_ = 0;  // buffers with a piece
  std::uint32_t reads_ = 0; // leases out
  std::uint32_t sent_ = 0;  // sent()
  bool due_ = false, closed_ = false, abandoned_ = false;
  std::uint64_t bytes_ = 0;
  room_block* blocks_ = nullptr;
  room_waiter* for_room_ = nullptr;  // the first of each line
  room_waiter* for_going_ = nullptr; // likewise
};

} // namespace detail
} // namespace vtr::http
