#include <vtr/uring/receive.hpp>

#include <algorithm>
#include <cerrno>
#include <linux/io_uring.h>
#include <linux/time_types.h>
#include <new>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/io/received_pieces.hpp>

namespace vtr::uring {

namespace detail {

// A stream's receiving half. It lives until the handle has gone and the kernel has ended its
// last operation: at most one, which every wait that goes on has.
struct receive_state : buffer_ring_user {
  // What the operation in the kernel does.
  enum class operation : std::uint8_t {
    none,
    selects, // a receive that picks a buffer when data is there
    behind,  // a receive behind the bytes of a joined block
    pauses,  // no buffer was left: a time-out, canceled when one is given back
  };

  ring* owner = nullptr;
  buffer_ring* buffers = nullptr; // null once it has gone, which only a closed stream survives
  int fd = -1;
  std::uint32_t most_unread = 0;
  io::received_pieces pieces;
  receive_wait* waiter = nullptr;
  ring::table_type::slot* slot = nullptr; // the operation's
  void* block = nullptr;                  // `behind`: the block that it holds
  std::uint64_t published_seen = 0;       // `selects`: the buffer ring's count when it began
  io::error failure{};                    // the connection's: waits for more throw it
  operation does = operation::none;
  bool woken = false; // `pauses`: a buffer came back for this stream
  bool ended = false; // the peer's output
  bool closed = false;
  bool handle_gone = false;
  bool in_event = false; // on_end runs: it frees the state itself

  // Whether `wait` is over, and how.
  [[nodiscard]] bool is_over(receive_wait& wait) noexcept;
  // Give the kernel an operation, which ends in end(); false when it takes none now.
  [[nodiscard]] bool receive() noexcept;
  [[nodiscard]] bool pause() noexcept;
  void cancel() noexcept { owner->cancel(*slot); }
  void finish() noexcept {
    if (handle_gone && slot == nullptr && !in_event) {
      if (buffers != nullptr)
        buffers->detach(*this);
      delete this;
    }
  }

private:
  [[nodiscard]] ::io_uring_sqe* submit(operation what, unsigned op, int on) noexcept;
  static void on_end(void* ctx, std::int64_t result) noexcept;
  void end(std::int64_t result) noexcept;
};

namespace {

// A stream in the line looks again after it also when nobody woke it.
constexpr ::__kernel_timespec looks_again{.tv_sec = 1, .tv_nsec = 0};

void came_back(buffer_ring_user& user) noexcept {
  auto& state = static_cast<receive_state&>(user);
  state.woken = true;
  state.cancel();
}

void buffer_ring_ends(buffer_ring_user& user) noexcept {
  auto& state = static_cast<receive_state&>(user);
  if (!state.closed)
    vtr::panic("uring::buffer_ring: destroyed before a tcp_receive_stream over it was closed");
  state.buffers = nullptr;
}

} // namespace

bool receive_state::is_over(receive_wait& wait) noexcept {
  if (closed) {
    wait.failure_ = io::error::closed;
  } else if (pieces.size() > wait.beyond_) {
    if (pieces.first().size() <= wait.beyond_)
      pieces.join(owner->pages());
    wait.said_ = io::arrival::data;
  } else if (ended) {
    if (pieces.first().size() != pieces.size())
      pieces.join(owner->pages());
    wait.said_ = io::arrival::ended;
  } else if (failure != io::error{}) {
    wait.failure_ = failure;
  } else if (wait.beyond_ >= most_unread) {
    wait.said_ = io::arrival::full;
  } else if (wait.canceled_) {
    wait.said_ = io::arrival::canceled;
  } else {
    return false;
  }
  return true;
}

::io_uring_sqe* receive_state::submit(operation what, unsigned op, int on) noexcept {
  slot = owner->table().allocate();
  if (slot == nullptr)
    return nullptr;
  const auto sqe = ops_base::prep(*owner, *slot, op, on);
  if (!sqe) {
    owner->table().release(*slot);
    slot = nullptr;
    return nullptr;
  }
  slot->payload.on_terminal = &on_end;
  slot->payload.ctx = this;
  owner->table().abandon(*slot); // the ring frees it at its end
  does = what;
  return *sqe;
}

bool receive_state::receive() noexcept {
  // Less lies here than the wait asks for, which is less than most_unread.
  const auto room = static_cast<std::uint32_t>(most_unread - pieces.size());
  const std::span<std::byte> behind = pieces.room_behind();
  ::io_uring_sqe* const sqe =
      submit(behind.empty() ? operation::selects : operation::behind, IORING_OP_RECV, fd);
  if (sqe == nullptr)
    return false;
  if (behind.empty()) {
    sqe->flags = IOSQE_BUFFER_SELECT;
    sqe->buf_group = buffers->group();
    sqe->len = room; // the kernel takes the buffer's length when that is less
    published_seen = buffers->stats().published;
  } else {
    sqe->addr = reinterpret_cast<std::uint64_t>(behind.data());
    sqe->len = static_cast<std::uint32_t>(std::min<std::size_t>(behind.size(), room));
    block = pieces.hold_last();
  }
  return true;
}

bool receive_state::pause() noexcept {
  ::io_uring_sqe* const sqe = submit(operation::pauses, IORING_OP_TIMEOUT, -1);
  if (sqe == nullptr)
    return false;
  sqe->addr = reinterpret_cast<std::uint64_t>(&looks_again);
  sqe->len = 1;
  woken = false;
  buffers->stand_in_line(*this);
  return true;
}

void receive_state::on_end(void* ctx, std::int64_t result) noexcept {
  auto* const state = static_cast<receive_state*>(ctx);
  state->in_event = true;
  state->end(result);
  state->in_event = false;
  state->finish();
}

void receive_state::end(std::int64_t result) noexcept {
  const operation did = std::exchange(does, operation::none);
  const std::uint32_t flags = std::exchange(slot, nullptr)->flags;
  const bool was_woken = std::exchange(woken, false);
  const auto came = static_cast<std::uint32_t>(result > 0 ? result : 0);

  if (did == operation::behind)
    pieces.landed(std::exchange(block, nullptr), closed ? 0 : came);
  if ((flags & IORING_CQE_F_BUFFER) && buffers != nullptr) {
    vtr::lease filled =
        buffers->take(static_cast<std::uint16_t>(flags >> IORING_CQE_BUFFER_SHIFT), came);
    if (came != 0 && !closed)
      pieces.append(std::move(filled)); // else it goes back here
  }
  if (did == operation::pauses) {
    if (buffers != nullptr)
      buffers->leave_line(*this);
  } else if (result == 0) {
    ended = true;
  } else if (result < 0 && result != -ECANCELED && result != -ENOBUFS) {
    failure = from_errno(static_cast<int>(-result));
  }

  if (waiter != nullptr && !is_over(*waiter)) {
    bool none_left = result == -ENOBUFS && !buffers->refill(published_seen);
    if (none_left && pieces.size() != 0) {
      // Who holds some while it waits for more could wait for others that do the same: it gives
      // them back, and goes on in a block of its own.
      pieces.join(owner->pages());
      none_left = false;
    }
    if (none_left ? pause() : receive())
      return;
    waiter->failure_ = io::error::no_buffer_space;
  }
  if (was_woken && buffers != nullptr)
    buffers->wake_next(); // this stream has no use for the buffer that it was woken for
  if (waiter != nullptr) {
    receive_wait& done = *std::exchange(waiter, nullptr);
    done.waits_ = false;
    done.unregister();
    done.reader_.resume();
  }
}

void close_receive(receive_state* state) noexcept {
  if (state == nullptr || state->closed)
    return;
  state->closed = true;
  state->pieces.clear();
  // A receive is ended by the ring with its descriptor; a pause has none.
  if (state->does == receive_state::operation::pauses)
    state->cancel();
}

void release_receive(receive_state* state) noexcept {
  if (state == nullptr)
    return;
  close_receive(state);
  state->handle_gone = true;
  state->finish();
}

std::span<const std::byte> received(const receive_state* state) noexcept {
  return state == nullptr ? std::span<const std::byte>{} : state->pieces.first();
}

void consume_received(receive_state* state, std::size_t count) noexcept {
  VTR_ASSERT(state != nullptr);
  state->pieces.consume(count);
}

vtr::lease take_received(receive_state* state, std::size_t count) noexcept {
  VTR_ASSERT(state != nullptr);
  return state->pieces.take(count);
}

void cancel_receive(io::cancel_registration* wait) noexcept {
  auto& canceled = *static_cast<receive_wait*>(wait);
  canceled.canceled_ = true;
  canceled.from_->cancel(); // its end ends the wait
}

} // namespace detail

receive_wait::~receive_wait() {
  if (!waits_)
    return;
  from_->waiter = nullptr;
  // A receive that picks its buffer goes on, and the next wait takes it over. Another one holds
  // a block or a place in the line for nobody.
  if (from_->does != detail::receive_state::operation::selects)
    from_->cancel();
}

bool receive_wait::await_ready() noexcept {
  VTR_ASSERT(from_ != nullptr); // moved from
  if (from_->waiter != nullptr)
    vtr::panic("uring::tcp_receive_stream: a wait began while another is out");
  canceled_ = stop_.requested();
  if (from_->is_over(*this))
    return true;
  if (from_->slot == nullptr && !from_->receive()) {
    failure_ = io::error::no_buffer_space;
    return true;
  }
  return false;
}

void receive_wait::await_suspend(std::coroutine_handle<> reader) noexcept {
  reader_ = reader;
  waits_ = true;
  from_->waiter = this;
  stop_.register_callback(*this, &detail::cancel_receive);
}

io::arrival receive_wait::await_resume() const {
  if (failure_ != io::error{})
    io::raise_failure(failure_);
  return said_;
}

detail::receive_state* detail::open_receive(int fd, buffer_ring& buffers,
                                            std::uint32_t most_unread) {
  if (fd < 0)
    io::raise_failure(io::error::closed);
  if (buffers.headroom() < io::received_pieces::head_size || most_unread == 0 ||
      most_unread > io::received_pieces::largest)
    io::raise_failure(io::error::invalid_argument);
  auto* const state = new (std::nothrow) receive_state;
  if (state == nullptr)
    vtr::out_of_memory("a receiving stream", sizeof(receive_state));
  state->buffer_came_back = &came_back;
  state->ring_ends = &buffer_ring_ends;
  state->owner = &buffers.owner();
  state->buffers = &buffers;
  state->fd = fd;
  state->most_unread = most_unread;
  buffers.attach(*state);
  return state;
}

} // namespace vtr::uring
