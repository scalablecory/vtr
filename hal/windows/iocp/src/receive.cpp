#include "native.hpp"

#include <algorithm>
#include <new>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/iocp/receive.hpp>

namespace vtr::iocp {

namespace detail {

// A stream's receiving half. It lives until the handle has gone and its last operation has ended:
// at most one, which every wait that goes on has.
struct receive_state final : io::receiving, line_place {
  // How an operation begins.
  enum class operation : std::uint8_t {
    waits,  // Windows has a receive of zero bytes
    looks,  // it ends in the port's next pass: there may be more
    stands, // in the line: the port's pass ends it with a buffer
  };

  port& on;
  socket_handle* socket;
  receive_buffers* buffers; // null once the stream is closed
  op_slot* op = nullptr;    // the operation's
  vtr::lease lent;          // the buffer that ended the wait in the line, until that has heard
  // The least that the next receive is given: more while the last ones were filled.
  std::uint32_t room = io::received_pieces::least_room;
  bool more_waits = false; // the last receive was filled
  bool must_stand = false; // there are bytes and no buffer
  bool handle_gone = false;
  bool in_event = false; // on_end runs: it frees the state itself

  receive_state(socket_handle& handle, receive_buffers& from) noexcept
      : receiving(from.owner().table().source()), on(from.owner()), socket(&handle),
        buffers(&from) {
    ++buffers->open_;
  }

  void leave_line() noexcept;
  // The stream is closed: they may go before the last operation.
  void forget_buffers() noexcept { --std::exchange(buffers, nullptr)->open_; }
  void finish() noexcept {
    if (handle_gone && op == nullptr && !in_event)
      delete this;
  }

private:
  [[nodiscard]] bool ask() noexcept override;
  void stop_asking() noexcept override;
  void nobody_waits() noexcept override;

  [[nodiscard]] bool begin(operation how) noexcept;
  static std::int64_t on_end(op_slot& s, std::int64_t result) noexcept;
  void end(std::int64_t result) noexcept;
  void receive(vtr::lease into) noexcept;
  std::uint32_t take(std::span<std::byte> into) noexcept;
  [[nodiscard]] vtr::lease a_buffer() noexcept;
};

namespace {
// The most that a receive behind a block is offered for its speed alone.
constexpr std::uint32_t most_room = 64 * 1024;
} // namespace

bool receive_state::begin(operation how) noexcept {
  op = on.table().allocate();
  if (op == nullptr)
    return false;
  op_slot& s = *op;
  native_operation& native = start_native(on, s);
  native.receiver = this;
  s.payload.on_terminal = &on_end;
  socket->track(s);
  on.table().abandon(s); // the port frees it at its end
  if (how == operation::looks) {
    on.ended(s, 0);
  } else if (how == operation::waits) {
    ::WSABUF nothing{0, nullptr};
    DWORD received = 0;
    DWORD flags = 0;
    const bool ok = ::WSARecv(socket->socket(), &nothing, 1, &received, &flags, &native.overlapped,
                              nullptr) == 0;
    started(on, s, ok, received);
  }
  return true;
}

bool receive_state::ask() noexcept {
  if (op != nullptr)
    return true; // a wait that was destroyed left it
  if (!std::exchange(must_stand, false)) {
    if (more_waits)
      return begin(operation::looks);
    settle(); // the peer may never say the rest
    return begin(operation::waits);
  }
  if (!begin(operation::stands))
    return false;
  buffers->line_.push_back(*this);
  on.serve(*buffers);
  return true;
}

void receive_state::leave_line() noexcept {
  intrusive_list<line_place>::erase(*this);
  on.ended(*op, 0);
}

void receive_state::stop_asking() noexcept {
  if (linked())
    leave_line();
  else
    on.cancel(*op);
}

// A receive of zero bytes goes on, and the next wait takes it over.
void receive_state::nobody_waits() noexcept {
  if (linked())
    leave_line();
}

// Takes what is there now, and waits for nothing. Returns how many bytes came; 0 says with
// `ended` or `failure` that no more will.
std::uint32_t receive_state::take(std::span<std::byte> into) noexcept {
  const auto size =
      static_cast<std::uint32_t>(std::min<std::size_t>(into.size(), most_unread - pieces.size()));
  ::WSABUF buffer{size, reinterpret_cast<char*>(into.data())};
  DWORD received = 0;
  DWORD flags = 0;
  more_waits = false;
  if (::WSARecv(socket->socket(), &buffer, 1, &received, &flags, nullptr, nullptr) != 0) {
    if (const int code = ::WSAGetLastError(); code != WSAEWOULDBLOCK)
      failure = from_win32(static_cast<std::uint32_t>(code));
    return 0;
  }
  ended = received == 0;
  more_waits = received == size;
  if (more_waits)
    room = std::min(std::max(room, size) * 2, most_room);
  else if (received < size / 4)
    room = io::received_pieces::least_room;
  return received;
}

// A buffer for a stream that has none. Empty when it has to stand in line, or learned that no
// bytes are there.
vtr::lease receive_state::a_buffer() noexcept {
  if (!buffers->has_line())
    if (vtr::lease free = buffers->pool().try_acquire(io::received_pieces::head_size);
        !free.empty())
      return free;
  // An end needs no buffer, and who has nothing to receive none yet.
  char first = 0;
  more_waits = false;
  const int there = ::recv(socket->socket(), &first, 1, MSG_PEEK);
  if (there > 0)
    must_stand = true;
  else if (there == 0)
    ended = true;
  else if (const int code = ::WSAGetLastError(); code != WSAEWOULDBLOCK)
    failure = from_win32(static_cast<std::uint32_t>(code));
  return {};
}

// One receive for a wait that goes on: into `into`, else behind what lies here, else into a
// buffer of the pool.
void receive_state::receive(vtr::lease into) noexcept {
  if (pieces.size() != 0) {
    // Who holds a part never stands in the line, where two could wait for each other: a block
    // of pages has the room that its buffer lacks.
    const auto wanted =
        static_cast<std::uint32_t>(std::min<std::size_t>(room, most_unread - pieces.size()));
    std::span<std::byte> behind = pieces.room_behind(wanted);
    if (behind.empty()) { // the last receive filled its buffer, so more may be there
      join(wanted);
      behind = pieces.room_behind(wanted);
    }
    void* const last = pieces.hold_last();
    pieces.landed(last, take(behind));
    return;
  }
  if (into.empty())
    into = a_buffer();
  if (into.empty())
    return;
  if (const std::uint32_t came = take(into.spare()); came != 0) {
    into.commit(came);
    pieces.append(std::move(into));
  }
}

std::int64_t receive_state::on_end(op_slot& s, std::int64_t result) noexcept {
  receive_state* const state = native_of(s).receiver;
  state->in_event = true;
  state->end(result);
  state->in_event = false;
  state->finish();
  return result;
}

void receive_state::end(std::int64_t result) noexcept {
  op = nullptr;
  if (result < 0 && !closed && result != failed(ERROR_OPERATION_ABORTED))
    failure = from_win32(static_cast<std::uint32_t>(-result));
  {
    vtr::lease into = std::move(lent); // one that nobody wants is the line's next
    if (result >= 0 && wants_more())
      receive(std::move(into));
  }
  if (wants_more()) {
    if (!ask())
      refuse();
    return;
  }
  resume_if_over();
}

receive_state* open_receive(socket_handle& socket, receive_buffers& buffers,
                            std::uint32_t most_unread) {
  if (!socket.valid())
    io::raise_failure(io::error::closed);
  if (buffers.pool().buffer_size() <= io::received_pieces::head_size || most_unread == 0 ||
      most_unread > io::received_pieces::largest)
    io::raise_failure(io::error::invalid_argument);
  // For the receives that don't wait. Overlapped ones are as before.
  u_long on = 1;
  if (::ioctlsocket(socket.socket(), FIONBIO, &on) != 0)
    io::raise_failure(from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
  auto* const state = new (std::nothrow) receive_state(socket, buffers);
  if (state == nullptr)
    vtr::out_of_memory("a receiving stream", sizeof(receive_state));
  state->most_unread = most_unread;
  return state;
}

void move_receive(receive_state* state, socket_handle& now) noexcept {
  if (state != nullptr)
    state->socket = &now;
}

void close_receive(receive_state* state) noexcept {
  if (state == nullptr || state->closed)
    return;
  state->closed = true;
  state->lent.reset();
  state->pieces.clear();
  if (state->linked())
    state->leave_line();
  state->forget_buffers();
}

void release_receive(receive_state* state) noexcept {
  if (state == nullptr)
    return;
  close_receive(state);
  state->handle_gone = true;
  state->finish();
}

io::receiving* receiving_of(receive_state* state) noexcept { return state; }

} // namespace detail

receive_buffers::~receive_buffers() {
  if (open_ != 0)
    vtr::panic("iocp::receive_buffers: destroyed before a tcp_receive_stream over it was closed");
  on_->withdraw(*this);
}

// Lends the pool's buffers to the first in the line, before the port can sleep: nothing gives one
// back while it does, since the pool is this thread's.
bool receive_buffers::lend(packet_source& source, bool) noexcept {
  auto& buffers = static_cast<receive_buffers&>(source);
  bool any = false;
  while (buffers.has_line()) {
    vtr::lease free = buffers.pool_->try_acquire(io::received_pieces::head_size);
    if (free.empty())
      break;
    auto& first = static_cast<detail::receive_state&>(*buffers.line_.pop_front());
    first.lent = std::move(free);
    buffers.on_->ended(*first.op, 0);
    any = true;
  }
  if (buffers.has_line())
    buffers.on_->serve(source);
  return any;
}

} // namespace vtr::iocp
