#include "native.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/rio/stream.hpp>

namespace vtr::rio::detail {

namespace {
// A request's id: the receive, or a piece's index above it.
constexpr std::uint64_t receive_id = 0;
constexpr std::uint64_t first_send_id = 1;

// lent_write::stream_word: whether the write's cancel was asked for, and above that bit the
// number of its pieces that Windows holds.
constexpr std::uint64_t cancel_bit = 1;
constexpr std::uint64_t one_piece = 2;
bool canceled(const io::lent_write& op) noexcept { return (op.stream_word & cancel_bit) != 0; }
bool under_way(const io::lent_write& op) noexcept { return op.stream_word >= one_piece; }

// A piece of a write that Windows holds.
struct piece {
  vtr::lease copy;                 // the buffer it was copied into; empty for one sent in place
  io::lent_write* write = nullptr; // null when the write ended before it
  std::uint32_t size = 0;
  bool busy = false;
};
} // namespace

struct stream_state final : socket_state {
  using socket_state::socket_state;

  iocp::socket_handle socket;
  io::lease_read* reader = nullptr; // the outstanding read while it waits
  vtr::lease receiving; // the buffer Windows fills; empty for the slot, or when nobody will read
  vtr::lease queued;    // received bytes that no read has taken yet
  vtr::lease slot;      // where receives wait, the stream's for good; empty without one
  RIO_BUF slot_at{};    // the same, as Windows takes it
  std::uint32_t in_slot = 0; // received bytes there that no read has taken yet
  io::write_list writes;     // pending writes in issue order
  std::array<piece, max_sends> pieces;
  std::uint32_t sends = 0;     // how many of them may be busy
  std::uint32_t busy = 0;      // how many are
  io::error read_failure{};    // the reads after what is queued end with it
  io::error write_failure{};   // a send failed: the pending and later writes end with it
  bool receive_posted = false; // Windows holds a receive
  bool flowing = false;        // the next receive goes into a buffer: the last filled a slot
  bool paused = false;         // the last receive left room in its buffer: a write ends the flow
  bool read_canceled = false;  // the outstanding read's cancel was asked for
  bool ended_by_peer = false;  // the peer's end arrived, after what is queued
  bool sends_deferred = false; // whether commit() has sends to tell of
  bool shut = false;           // the end of the stream was sent
  bool shut_asked = false;     // a shutdown write was issued: later writes end closed
  bool output_broken = false;  // a write was canceled in part: later writes are aborted
  bool closed = false;         // the handle was closed: every operation ends closed

  void completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept override;
  bool run() noexcept override;
  void cut() noexcept override;

  void close_socket() noexcept;
  bool take_slot(std::uint32_t size);
  bool receive_into(RIO_BUF into) noexcept;
  bool post_receive() noexcept;
  bool empty_slot() noexcept;
  std::coroutine_handle<> serve_reader() noexcept;
  void received(std::int32_t status, std::uint32_t bytes) noexcept;
  void close(bool reset) noexcept;
  void close_when_answered() noexcept;

  piece* next_piece(io::lent_write& op) noexcept;
  void commit() noexcept;
  bool send_piece(io::lent_write& op) noexcept;
  void send_more() noexcept;
  bool in_place(const io::lent_write& op) const noexcept;
  void let_go(const io::lent_write& op) noexcept;
  std::optional<io::error> end_of(io::lent_write& front) noexcept;
  bool end_canceled() noexcept;
  bool move_writes() noexcept;
};

// --- the socket ---------------------------------------------------------------------------

void stream_state::close_socket() noexcept {
  on->end_closing(*this);
  socket.close();
  on->socket_closed(*this);
}

void stream_state::cut() noexcept {
  if (!open)
    return;
  // Lingering for no time resets the connection, and ends the sends that the peer has not
  // taken.
  const ::linger now{1, 0};
  (void)::setsockopt(socket.socket(), SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&now),
                     sizeof now);
  close_socket();
}

void stream_state::close(bool reset) noexcept {
  if (std::exchange(closed, true))
    return;
  const bool unread = !queued.empty() || in_slot != 0;
  queued.reset();
  if (reader != nullptr || !writes.empty())
    on->due(*this);
  if (!open)
    return; // reset by a write's cancel
  if (reset || !writes.empty() || (unread && busy != 0)) {
    cut();
    return;
  }
  commit(); // pieces of canceled writes
  if (!open)
    return;
  if (unread || read_failure != io::error{} ||
      (!std::exchange(shut, true) && ::shutdown(socket.socket(), SD_SEND) != 0)) {
    close_socket();
    return;
  }
  if (!ended_by_peer && !receive_posted) {
    // Nobody reads these bytes: only whether some arrive, or the end, matters.
    if (!receive_into(part(on->unread(), on->unread().bytes().data(), engine::unread_bytes))) {
      close_socket();
      return;
    }
  }
  on->begin_closing(*this);
  close_when_answered();
}

// Closes the socket of a closed stream once the peer cannot lose anything by it.
void stream_state::close_when_answered() noexcept {
  if (!is_closing || receive_posted || busy != 0)
    return;
  ++(ended_by_peer ? on->counts().closed_clean : on->counts().closed_by_peer);
  close_socket();
}

// --- reading ------------------------------------------------------------------------------

// Gives the stream a slot of `size` bytes. False when the engine has none to give. Throws:
// std::bad_alloc.
bool stream_state::take_slot(std::uint32_t size) {
  registered_pool& pool = on->slots(size);
  slot = pool.try_acquire();
  if (slot.empty())
    return false;
  const auto spare = slot.spare();
  slot_at = part(*pool.region_of(spare), spare.data(), spare.size());
  return true;
}

// Hands Windows memory to receive into. False when the connection is gone.
bool stream_state::receive_into(RIO_BUF into) noexcept {
  if (functions().RIOReceive(requests(), &into, 1, 0, reinterpret_cast<void*>(receive_id)) == FALSE)
    return false;
  receive_posted = true;
  on->started(*this);
  return true;
}

// Has Windows receive into the slot, or into a buffer where that is too small. False when
// there is none, or the connection is gone (read_failure says so then).
bool stream_state::post_receive() noexcept {
  RIO_BUF into = slot_at;
  vtr::lease buffer;
  if (slot.empty() || flowing) {
    buffer = on->buffers().try_acquire();
    if (buffer.empty())
      return false;
    const auto spare = buffer.spare();
    into = part(*on->regions().region_of(spare), spare.data(), spare.size());
  }
  if (!receive_into(into)) {
    read_failure = last_error();
    return false;
  }
  receiving = std::move(buffer);
  return true;
}

// Moves what is in the slot to `queued`. False when there is no buffer for it.
bool stream_state::empty_slot() noexcept {
  queued = on->buffers().try_acquire();
  if (queued.empty())
    return false;
  const std::uint32_t size = std::exchange(in_slot, 0);
  std::memcpy(queued.append(size).data(), slot.spare().data(), size);
  return true;
}

// Ends the outstanding read if it can end now, else makes sure that a receive serves it.
// Returns the coroutine to resume (null when none).
std::coroutine_handle<> stream_state::serve_reader() noexcept {
  io::lease_read* op = reader;
  if (op == nullptr)
    return {};
  std::coroutine_handle<> waiter;
  if (closed) {
    waiter = op->end(io::error::closed);
  } else if (read_canceled) {
    waiter = op->end(io::error::canceled); // what came stays queued
  } else if (!queued.empty() || (in_slot != 0 && empty_slot())) {
    waiter = op->deliver(std::move(queued));
  } else if (in_slot != 0) { // it stays there for the next read
    ++on->counts().no_buffer;
    waiter = op->end(io::error::no_buffer_space);
  } else if (ended_by_peer) {
    waiter = op->deliver({});
  } else if (read_failure != io::error{}) {
    waiter = op->end(read_failure);
  } else if (receive_posted || post_receive()) {
    return {};
  } else if (read_failure != io::error{}) {
    waiter = op->end(read_failure);
  } else {
    ++on->counts().no_buffer;
    waiter = op->end(io::error::no_buffer_space);
  }
  reader = nullptr;
  read_canceled = false;
  return waiter;
}

void stream_state::received(std::int32_t status, std::uint32_t bytes) noexcept {
  receive_posted = false;
  vtr::lease buffer = std::move(receiving);
  if (status == 0 && bytes == 0) {
    ended_by_peer = true;
  } else if (status != 0) {
    if (read_failure == io::error{})
      read_failure = iocp::from_win32(static_cast<std::uint32_t>(status));
  } else if (!closed) {
    flowing = bytes >= slot_at.Length;
    paused = bytes < buffer.tailroom();
    if (buffer.empty()) {
      in_slot = bytes;
      return;
    }
    buffer.commit(bytes);
    queued = std::move(buffer);
  }
}

// --- writing ------------------------------------------------------------------------------

// A piece for the next bytes of `op`, with what is copied in its buffer; null when all are
// busy or there is no buffer.
piece* stream_state::next_piece(io::lent_write& op) noexcept {
  if (busy == sends)
    return nullptr;
  auto& free = *std::ranges::find_if(pieces, [](const piece& p) { return !p.busy; });
  const auto rest = op.bytes().subspan(op.taken);
  // Well below what a request's 32-bit length and Windows' own accounting take.
  constexpr std::size_t most = std::size_t{1} << 30;
  if (on->regions().region_of(rest) != nullptr) {
    free.size = static_cast<std::uint32_t>(std::min(rest.size(), most));
    return &free;
  }
  free.copy = on->buffers().try_acquire();
  if (free.copy.empty())
    return nullptr;
  free.size = static_cast<std::uint32_t>(std::min<std::size_t>(rest.size(), free.copy.capacity()));
  std::memcpy(free.copy.append(free.size).data(), rest.data(), free.size);
  return &free;
}

// Tells Windows of the sends queued since the last time, all at once: run() does before the
// port can sleep, and whatever sends the end of the stream does before that.
void stream_state::commit() noexcept {
  if (!std::exchange(sends_deferred, false) || !open)
    return;
  ++on->counts().commits;
  if (functions().RIOSend(requests(), nullptr, 0, RIO_MSG_COMMIT_ONLY, nullptr) != FALSE)
    return;
  // Windows would never end them: only the end of the socket does.
  if (write_failure == io::error{})
    write_failure = last_error();
  cut();
}

// Queues the next piece of `op`; commit() tells Windows. False when it could not.
bool stream_state::send_piece(io::lent_write& op) noexcept {
  piece* next = next_piece(op);
  if (next == nullptr)
    return false;
  const std::byte* from =
      next->copy.empty() ? op.bytes().data() + op.taken : next->copy.bytes().data();
  RIO_BUF out = part(*on->regions().region_of({from, next->size}), from, next->size);
  const std::uint64_t id = first_send_id + static_cast<std::uint64_t>(next - pieces.data());
  if (functions().RIOSend(requests(), &out, 1, RIO_MSG_DEFER, reinterpret_cast<void*>(id)) ==
      FALSE) {
    write_failure = last_error();
    next->copy.reset();
    return false;
  }
  next->busy = true;
  next->write = &op;
  ++busy;
  op.taken += next->size;
  op.stream_word += one_piece;
  sends_deferred = true;
  on->started(*this);
  on->due(*this);
  return true;
}

// Queues as much of the pending writes as Windows may hold, in their order.
void stream_state::send_more() noexcept {
  if (closed || !open || output_broken || write_failure != io::error{})
    return;
  bool more = true;
  writes.for_each([&](io::lent_write& op) {
    if (canceled(op) && op.taken == 0)
      return; // nothing of it is sent
    while (more && op.taken < op.bytes().size())
      more = !canceled(op) && send_piece(op);
  });
}

bool stream_state::in_place(const io::lent_write& op) const noexcept {
  return std::ranges::any_of(
      pieces, [&](const piece& p) { return p.busy && p.write == &op && p.copy.empty(); });
}
// The pieces of `op`, all copies, go on without it.
void stream_state::let_go(const io::lent_write& op) noexcept {
  for (piece& p : pieces)
    if (p.busy && p.write == &op)
      p.write = nullptr;
}

// What the first pending write ends with now, or nothing while it waits.
std::optional<io::error> stream_state::end_of(io::lent_write& front) noexcept {
  const bool all_taken = front.taken == front.bytes().size();
  const bool shuts = front.mode().ends();
  if (under_way(front)) {
    if (!canceled(front) || !open)
      return {};
    if (in_place(front)) {
      output_broken = true;
      read_failure = io::error::connection_aborted;
      cut();
      return {}; // its pieces are ending
    }
    let_go(front);
    if (all_taken && !shuts)
      return io::error{};
    output_broken = true;
    return io::error::canceled;
  }
  if (closed)
    return io::error::closed;
  if (canceled(front) && (!all_taken || !open)) {
    output_broken |= front.taken != 0;
    return io::error::canceled;
  }
  if (write_failure != io::error{})
    return write_failure;
  if (output_broken)
    return io::error::connection_aborted;
  if (!all_taken) {
    if (busy != 0) // one of those let go brings a buffer back
      return {};
    output_broken = front.taken != 0;
    ++on->counts().no_buffer;
    return io::error::no_buffer_space;
  }
  if (!shuts)
    return io::error{};
  commit(); // pieces of canceled writes
  if (!open)
    return write_failure;
  shut = true;
  return ::shutdown(socket.socket(), SD_SEND) == 0 ? io::error{} : last_error();
}

// Ends the canceled writes that have sent nothing, wherever they are. True when a coroutine
// was resumed.
bool stream_state::end_canceled() noexcept {
  bool resumed = false;
  for (;;) {
    io::lent_write* found = nullptr;
    writes.for_each([&](io::lent_write& op) {
      if (found == nullptr && canceled(op) && op.taken == 0)
        found = &op;
    });
    if (found == nullptr)
      return resumed;
    io::write_list::erase(*found);
    // A resumed coroutine may change the list: search it again after each.
    resumed |= resume(found->end(closed ? io::error::closed : io::error::canceled));
  }
}

// Moves the writes on, from the loop. True when a coroutine was resumed.
bool stream_state::move_writes() noexcept {
  bool resumed = end_canceled();
  for (;;) {
    send_more();
    if (writes.empty())
      return resumed;
    io::lent_write& front = writes.front();
    const auto code = end_of(front);
    if (!code)
      return resumed;
    io::write_list::erase(front);
    resumed |= resume(front.end(*code));
  }
}

// --- events -------------------------------------------------------------------------------

void stream_state::completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept {
  if (id == receive_id) {
    received(status, bytes);
    close_when_answered();
    resume(serve_reader());
    return;
  }
  piece& ended = pieces[id - first_send_id];
  ended.busy = false;
  ended.copy.reset(); // before more is sent: a write that goes on finds this buffer free
  --busy;
  if (ended.write != nullptr)
    std::exchange(ended.write, nullptr)->stream_word -= one_piece;
  if (status != 0 || bytes != ended.size) {
    if (write_failure == io::error{})
      write_failure = status != 0 ? iocp::from_win32(static_cast<std::uint32_t>(status))
                                  : io::error::io_failure;
  }
  close_when_answered();
  move_writes();
}

bool stream_state::run() noexcept {
  const bool read = resume(serve_reader());
  const bool wrote = move_writes();
  commit(); // last: moving the writes on queues more
  return read || wrote;
}

// --- what the stream calls ----------------------------------------------------------------

io::outcome<stream_state*> open_stream(engine& on, iocp::native_socket socket,
                                       const stream_options& options) {
  if (options.sends == 0 || options.sends > max_sends || on.options().buffer_size == 0)
    io::raise_failure(io::error::invalid_argument);
  auto state = std::make_unique<stream_state>(on);
  state->is_connection = true;
  // One as large as a buffer would save nothing.
  constexpr auto unit = static_cast<std::uint32_t>(vtr::buffer_pool::alignment);
  if (options.slot_bytes != 0 && options.slot_bytes < on.options().buffer_size &&
      !state->take_slot((options.slot_bytes + unit - 1) / unit * unit))
    return std::unexpected(io::error::no_buffer_space);
  if (!on.open_queue(*state, socket, 1, options.sends)) {
    const std::uint32_t why = on.last_refusal().windows_error;
    const io::error code = why != 0 ? iocp::from_win32(why) : io::error::no_buffer_space;
    if (code == io::error::no_buffer_space)
      return std::unexpected(code);
    // Windows' answer for a socket that was not opened for it; a closed one's is `closed`.
    io::raise_failure(code == io::error::unsupported ? io::error::invalid_argument : code);
  }
  state->sends = options.sends;
  on.handle_made();
  return state.release();
}

void own_socket(stream_state& state, iocp::socket_handle socket) noexcept {
  state.socket = std::move(socket);
}

void close_stream(stream_state* state, bool reset) noexcept {
  if (state != nullptr)
    in_event(*state, [&] { state->close(reset); });
}

void release_stream(stream_state* state) noexcept {
  if (state == nullptr)
    return;
  state->on->handle_gone();
  state->handle_gone = true;
  close_stream(state, false);
}

vtr::buffer_pool& stream_buffers(stream_state& state) noexcept { return state.on->buffers(); }

iocp::native_socket stream_socket(const stream_state* state) noexcept {
  return state != nullptr && !state->closed ? state->socket.socket() : iocp::no_socket;
}

void stream_read_ops::issue(stream_state& state, io::lease_read& op) noexcept {
  if (state.reader != nullptr)
    vtr::panic("rio: a read was issued on a stream while another is outstanding");
  state.reader = &op;
  state.read_canceled = op.token().requested(); // canceled before the call: no receive
  // Ended now (await_ready then): no coroutine is resumed from inside the call.
  (void)state.serve_reader();
}

void stream_read_ops::cancel(stream_state& state, io::lease_read& op) noexcept {
  if (state.reader != &op)
    return;
  state.read_canceled = true;
  state.on->due(state);
}

void stream_write_ops::issue(stream_state& state, io::lent_write& op) noexcept {
  io::error refused{};
  if (state.closed || state.shut_asked)
    refused = io::error::closed;
  else if (state.write_failure != io::error{})
    refused = state.write_failure;
  else if (state.output_broken)
    refused = io::error::connection_aborted;
  else if (op.token().requested())
    refused = io::error::canceled; // before the call: nothing is sent
  if (refused != io::error{}) {
    (void)op.end(refused);
    return;
  }
  if (state.paused)
    state.flowing = false; // an answer to all that came: the next bytes may be long in coming
  state.shut_asked = op.mode().ends();
  const bool now = op.mode().level() == io::flush;
  state.writes.push_back(op);
  state.send_more();
  if (&state.writes.front() == &op) { // else it ends in its turn
    if (const auto code = state.end_of(op)) {
      io::write_list::erase(op);
      (void)op.end(*code);
    }
  }
  if (now) // also when none of it was queued: what the writes before it queued goes
    state.commit();
}

void stream_write_ops::cancel(stream_state& state, io::lent_write& op) noexcept {
  if (!op.linked())
    return;
  op.stream_word |= cancel_bit;
  state.on->due(state);
}

} // namespace vtr::rio::detail
