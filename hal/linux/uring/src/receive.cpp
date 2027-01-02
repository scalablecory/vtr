#include <vtr/uring/receive.hpp>

#include <algorithm>
#include <cerrno>
#include <linux/io_uring.h>
#include <linux/time_types.h>
#include <new>
#include <sys/socket.h>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/io/received_pieces.hpp>

namespace vtr::uring {

namespace detail {

// A stream's receiving half. It lives until the handle has gone and the kernel has ended its
// last operation: at most one, which every wait that goes on has.
struct receive_state : receive_user {
  // What the operation in the kernel does.
  enum class operation : std::uint8_t {
    none,
    selects, // a receive that picks a buffer when data is there
    flows,   // the same for each arrival, until it gave its total; also while nobody waits
    behind,  // a receive behind the bytes of a joined block
    pauses,  // in the line for a buffer: a time-out, canceled when one is lent
  };

  ring* owner = nullptr;
  receive_buffers* buffers = nullptr; // null once it has gone, which only a closed stream survives
  int fd = -1;
  std::uint32_t most_unread = 0;
  io::received_pieces pieces;
  receive_wait* waiter = nullptr;
  ring::table_type::slot* slot = nullptr; // the operation's
  void* block = nullptr;                  // `behind`: the block that it holds
  vtr::lease lent;                        // `pauses`: the buffer that ends it, until it has ended
  std::uint64_t published_seen = 0;       // `selects`: the buffer ring's count when it began
  std::uint32_t offered = 0;              // `behind`: the room that it was given
  // The least that the next one is given: more while the kernel has filled it each time.
  std::uint32_t room = io::received_pieces::least_room;
  io::error failure{}; // the connection's: waits for more throw it
  operation does = operation::none;
  bool data_waits = false; // the last receive left some in the kernel
  bool ended = false;      // the peer's output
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
  // What a receive gave that gave no bytes: 0, or a negated errno.
  void heard(std::int64_t result) noexcept;
  void land(std::int64_t came) noexcept;
  [[gnu::cold, gnu::noinline]] void end_pause() noexcept;
  [[gnu::cold, gnu::noinline]] void find_no_buffer() noexcept;
};

namespace {

// Who stands in the line looks again after it also when nobody lent a buffer.
constexpr ::__kernel_timespec looks_again{.tv_sec = 1, .tv_nsec = 0};
// The most that a receive behind a block is offered for its speed alone.
constexpr std::uint32_t most_room = 64 * 1024;

void take_lent(receive_user& user, vtr::lease buffer) noexcept {
  auto& state = static_cast<receive_state&>(user);
  state.lent = std::move(buffer);
  if (state.slot != nullptr) // else it has just asked for it itself
    state.cancel();
}

void buffers_end(receive_user& user) noexcept {
  auto& state = static_cast<receive_state&>(user);
  if (!state.closed)
    vtr::panic("uring::receive_buffers: destroyed before a tcp_receive_stream over it was closed");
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
  const auto most = static_cast<std::uint32_t>(most_unread - pieces.size());
  std::span<std::byte> behind;
  if (pieces.size() != 0) {
    // A part whose rest the peer may never send holds no buffer. While more is there already, two
    // pieces are joined: bytes that come in small segments would hold a buffer for each otherwise.
    if (!data_waits)
      pieces.settle(owner->pages());
    else if (pieces.first().size() != pieces.size())
      pieces.join(owner->pages());
    behind = pieces.room_behind(std::min(room, most));
  }
  // One submission for many arrivals: the kernel ends it once `total` bytes came, the last
  // arrival whole. So what comes unasked is less than two buffers' bytes, which has to fit. It
  // tries the socket before it polls, which takes a buffer for the moment: one has to be there.
  const std::uint32_t arrival = buffers->largest_arrival(), total = arrival / 2 + 1;
  const bool flows = pieces.size() == 0 && arrival + total - 1 <= most &&
                     buffers->stats().ready != 0 && buffers->kernel_bounds();
  ::io_uring_sqe* const sqe = submit(!behind.empty() ? operation::behind
                                     : flows         ? operation::flows
                                                     : operation::selects,
                                     IORING_OP_RECV, fd);
  if (sqe == nullptr)
    return false;
  if (behind.empty()) {
    sqe->flags = IOSQE_BUFFER_SELECT;
    sqe->buf_group = buffers->group();
    sqe->len = most; // the kernel takes the buffer's length when that is less
    if (flows) {
      slot->payload.multishot = true;
      sqe->len = arrival;
      sqe->optlen = total;
      // Never with POLL_FIRST: when bytes and a reset lie there before it is submitted, it would
      // give the bytes and then wait for ever (Linux 6.18).
      sqe->ioprio = IORING_RECV_MULTISHOT;
    } else if (!data_waits) {
      // The kernel picks the buffer before it looks at the socket, unless it polls first. A
      // stream without data would find out that there is none, and stand in line for one.
      sqe->ioprio = IORING_RECVSEND_POLL_FIRST;
    }
    published_seen = buffers->stats().published;
  } else {
    offered = static_cast<std::uint32_t>(std::min<std::size_t>(behind.size(), most));
    sqe->addr = reinterpret_cast<std::uint64_t>(behind.data());
    sqe->len = offered;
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
  return true;
}

void receive_state::on_end(void* ctx, std::int64_t result) noexcept {
  auto* const state = static_cast<receive_state*>(ctx);
  state->in_event = true;
  state->end(result);
  state->in_event = false;
  state->finish();
}

void receive_state::heard(std::int64_t result) noexcept {
  if (closed)
    return;
  if (result == 0) {
    // A write may have heard of the connection's failure before.
    failure = owner->lost(fd);
    ended = failure == io::error{};
  } else if (result != -ECANCELED && result != -EAGAIN) {
    failure = from_errno(static_cast<int>(-result));
  }
}

void receive_state::land(std::int64_t came) noexcept {
  const auto bytes = static_cast<std::uint32_t>(came > 0 ? came : 0);
  pieces.landed(std::exchange(block, nullptr), closed ? 0 : bytes);
  if (bytes == offered)
    room = std::min(std::max(room, offered) * 2, most_room);
  else if (bytes < offered / 4)
    room = io::received_pieces::least_room;
}

// The pause is over: with a buffer, for which the data lies there, or without, or nobody waits.
void receive_state::end_pause() noexcept {
  if (closed || waiter == nullptr || waiter->canceled_) {
    lent.reset(); // to the next in the line
    return;
  }
  if (lent.empty())
    buffers->serve_line(); // which may lend to this one
  if (lent.empty()) {
    if (buffers->stats().ready != 0)
      buffers->leave_line(*this); // one lies in the kernel's ring, which nobody lent
    return;
  }
  vtr::lease into = std::move(lent);
  const std::span<std::byte> spare = into.spare();
  const ::ssize_t came =
      ::recv(fd, spare.data(), std::min<std::size_t>(spare.size(), most_unread), MSG_DONTWAIT);
  if (came > 0) {
    into.commit(static_cast<std::size_t>(came));
    pieces.append(std::move(into));
  } else {
    heard(came == 0 ? 0 : -errno);
  }
}

// The kernel had no buffer for a wait that goes on, and the pool may have none either.
void receive_state::find_no_buffer() noexcept {
  data_waits = false;
  if (!buffers->has_line() && buffers->refill(published_seen))
    return;
  if (pieces.size() != 0) {
    // Who holds some while it waits for more could wait for others that do the same: it gives
    // them back, and goes on in a block of its own.
    pieces.join(owner->pages());
    return;
  }
  // An end needs no buffer, and who has nothing to receive none yet.
  std::byte first;
  const ::ssize_t there = ::recv(fd, &first, 1, MSG_PEEK | MSG_DONTWAIT);
  if (there > 0)
    buffers->stand_in_line(*this);
  else
    heard(there == 0 ? 0 : -errno);
}

void receive_state::end(std::int64_t result) noexcept {
  const operation did = does;
  const std::uint32_t flags = slot->flags;
  const bool goes_on = (flags & IORING_CQE_F_MORE) != 0; // only of `flows`
  if (!goes_on) {
    does = operation::none;
    slot = nullptr;
  }
  if (did == operation::flows && result == -EINVAL) {
    // A kernel without the bound. Once more, as `selects`; a fault of the socket comes again.
    if (buffers != nullptr)
      buffers->kernel_refused_bound();
    result = -EAGAIN;
  }

  if (did == operation::behind)
    land(result);
  if ((flags & IORING_CQE_F_BUFFER) && buffers != nullptr) {
    const auto came = static_cast<std::uint32_t>(result > 0 ? result : 0);
    vtr::lease filled =
        buffers->take(static_cast<std::uint16_t>(flags >> IORING_CQE_BUFFER_SHIFT), came);
    if (came != 0 && !closed) { // else it goes back here
      if (waiter != nullptr && (did == operation::selects || pieces.size() == 0))
        pieces.append(std::move(filled));
      else
        pieces.append_copy(owner->pages(), filled.bytes());
    }
  }
  if (did == operation::pauses) {
    end_pause();
  } else {
    data_waits = (flags & IORING_CQE_F_SOCK_NONEMPTY) != 0;
    if (result <= 0 && result != -ENOBUFS)
      heard(result);
  }

  if (waiter != nullptr && !is_over(*waiter)) {
    if (result == -ENOBUFS)
      find_no_buffer();
    if (!is_over(*waiter)) {
      if (goes_on) {
        pieces.settle(owner->pages()); // the peer may never say the rest
        return;
      }
      if (in_line() ? pause() : receive())
        return;
      waiter->failure_ = io::error::no_buffer_space;
    }
  }
  if (in_line())
    buffers->leave_line(*this);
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
  if (state->in_line())
    state->buffers->leave_line(*state); // before its own buffers go back to the line
  state->lent.reset();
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
  using operation = detail::receive_state::operation;
  if (from_->does == operation::behind || from_->does == operation::pauses)
    from_->cancel();
}

bool receive_wait::await_ready() noexcept {
  VTR_ASSERT(from_ != nullptr); // moved from
  if (from_->waiter != nullptr)
    vtr::panic("uring::tcp_receive_stream: a wait began while another is out");
  canceled_ = stop_.requested();
  if (from_->is_over(*this))
    return true;
  if (from_->slot != nullptr) {
    // A part that lies here holds no buffer while its rest may never come.
    if (from_->does == detail::receive_state::operation::flows && from_->pieces.size() != 0)
      from_->pieces.settle(from_->owner->pages());
    return false;
  }
  if (from_->receive())
    return false;
  failure_ = io::error::no_buffer_space;
  return true;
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

detail::receive_state* detail::open_receive(int fd, receive_buffers& buffers,
                                            std::uint32_t most_unread) {
  if (fd < 0)
    io::raise_failure(io::error::closed);
  if (buffers.headroom() < io::received_pieces::head_size || most_unread == 0 ||
      most_unread > io::received_pieces::largest)
    io::raise_failure(io::error::invalid_argument);
  auto* const state = new (std::nothrow) receive_state;
  if (state == nullptr)
    vtr::out_of_memory("a receiving stream", sizeof(receive_state));
  state->lend = &take_lent;
  state->buffers_end = &buffers_end;
  state->owner = &buffers.owner();
  state->buffers = &buffers;
  state->fd = fd;
  state->most_unread = most_unread;
  buffers.attach(*state);
  return state;
}

} // namespace vtr::uring
