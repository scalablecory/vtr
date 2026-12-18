#include <vtr/uring/exchange.hpp>

#include <cerrno>
#include <coroutine>
#include <linux/io_uring.h>
#include <new>
#include <sys/socket.h>
#include <unistd.h>

namespace vtr::uring::detail {

// One stream's state (exchange.hpp's header comment). Freed by maybe_free once the handle
// is gone, nothing of it is in the kernel and no completion handler of it is running.
struct exchange_state : buffer_waiter {
  ring* owner = nullptr;            // the ring its operations go through
  buffer_ring* bufs = nullptr;      // where its receives take buffers
  int fd = -1;                      // the socket; -1 once closed
  io::lease_read* reader = nullptr; // the outstanding read while it waits
  vtr::lease queued;                // a received buffer no read has taken yet
  io::write_list writes;            // pending writes in issue order; the front is sending
  ring::table_type::slot* recv_slot = nullptr; // the receive in flight
  ring::table_type::slot* send_slot = nullptr; // the front write's send in flight
  ring::table_type::slot* kick_slot = nullptr; // the NOP in flight
  std::uint64_t recycled_seen = 0; // the buffer ring's recycled count when recv was submitted
  io::error read_failure{};        // a receive failed: reads after the queue end with it
  io::error write_failure{};       // a send failed: the writes after it end with it
  exchange_stats stats;
  unsigned in_event = 0;      // completion handlers of this state running (nested)
  bool eof = false;           // the peer's output ended after what is queued
  bool read_canceled = false; // the outstanding read's cancel was asked for
  bool closed = false;        // close_exchange ran: operations end with closed
  bool write_shut = false;    // a shutdown write was issued: later writes end with closed
  bool output_broken = false; // a write was canceled partway: later writes are aborted
  bool handle_gone = false;   // release_exchange ran
};

namespace {

// lent_write::stream_word: the write's cancel was asked for.
constexpr std::uint64_t cancel_bit = 1;

void on_recv(void* ctx, std::int64_t res) noexcept;
void on_send(void* ctx, std::int64_t res) noexcept;
void on_kick(void* ctx, std::int64_t res) noexcept;

// A slot for an operation of `st` whose completion runs `handler`, abandoned at once (the
// ring frees it at the terminal completion) and its SQE: null when either is exhausted.
::io_uring_sqe* submit(exchange_state& st, unsigned op, int fd,
                       void (*handler)(void*, std::int64_t) noexcept,
                       ring::table_type::slot*& out_slot) noexcept {
  ring::table_type::slot* slot = st.owner->table().allocate();
  if (slot == nullptr)
    return nullptr;
  auto e = ops_base::prep(*st.owner, *slot, op, fd);
  if (!e) {
    st.owner->table().release(*slot);
    return nullptr;
  }
  slot->payload.on_terminal = handler;
  slot->payload.ctx = &st;
  st.owner->table().abandon(*slot);
  out_slot = slot;
  return *e;
}

bool post_recv(exchange_state& st) noexcept {
  ::io_uring_sqe* e = submit(st, IORING_OP_RECV, st.fd, &on_recv, st.recv_slot);
  if (e == nullptr)
    return false;
  e->flags = IOSQE_BUFFER_SELECT;
  e->buf_group = st.bufs->group();
  st.recycled_seen = st.bufs->stats().recycled;
  ++st.stats.recvs;
  return true;
}

// Submits a NOP whose completion ends what waits for an event (one at a time). False when
// none could be submitted: the operation then ends at the stream's next completion.
bool kick(exchange_state& st) noexcept {
  if (st.kick_slot != nullptr)
    return true;
  if (submit(st, IORING_OP_NOP, -1, &on_kick, st.kick_slot) == nullptr)
    return false;
  ++st.stats.kicks;
  return true;
}

void maybe_free(exchange_state* st) noexcept {
  if (st->handle_gone && st->in_event == 0 && st->recv_slot == nullptr &&
      st->send_slot == nullptr && st->kick_slot == nullptr && !st->linked()) {
    VTR_ASSERT(st->reader == nullptr && st->writes.empty());
    delete st;
  }
}

// Ends the outstanding read if it can end now, else makes sure a receive serves it.
// Returns the coroutine to resume (null when none).
std::coroutine_handle<> serve_reader(exchange_state& st) noexcept {
  io::lease_read* op = st.reader;
  if (op == nullptr)
    return {};
  std::coroutine_handle<> waiter;
  if (st.closed) {
    waiter = op->end(io::error::closed);
  } else if (st.read_canceled) {
    waiter = op->end(io::error::canceled); // what came stays queued
  } else if (!st.queued.empty()) {
    waiter = op->deliver(std::move(st.queued));
  } else if (st.read_failure != io::error{}) {
    waiter = op->end(st.read_failure);
  } else if (st.eof) {
    waiter = op->deliver({});
  } else {
    if (st.recv_slot != nullptr || st.linked() || post_recv(st))
      return {};
    waiter = op->end(io::error::no_buffer_space);
  }
  st.reader = nullptr;
  st.read_canceled = false;
  return waiter;
}

// Sends the rest of the front write. False when no slot or SQE was free.
bool send_front(exchange_state& st, io::lent_write& w) noexcept {
  ::io_uring_sqe* e = submit(st, IORING_OP_SEND, st.fd, &on_send, st.send_slot);
  if (e == nullptr)
    return false;
  const auto rest = w.bytes().subspan(w.taken);
  e->addr = reinterpret_cast<std::uint64_t>(rest.data());
  e->len = static_cast<std::uint32_t>(rest.size());
  e->msg_flags = MSG_NOSIGNAL | MSG_WAITALL;
  ++st.stats.sends;
  return true;
}

io::error shutdown_now(exchange_state& st) noexcept {
  return ::shutdown(st.fd, SHUT_WR) < 0 ? from_errno(errno) : io::error{};
}

// What the front write ends with now, or nothing (sent_more: its send was submitted).
struct front_step {
  bool ends;
  io::error code;
};
front_step step_front(exchange_state& st, io::lent_write& w) noexcept {
  if (st.closed)
    return {true, io::error::closed};
  if (st.write_failure != io::error{})
    return {true, st.write_failure};
  if (st.output_broken)
    return {true, io::error::connection_aborted};
  if (w.taken < w.bytes().size()) {
    if (w.stream_word & cancel_bit) {
      if (w.taken != 0) // cut: what follows would not join the bytes the peer got
        st.output_broken = true;
      return {true, io::error::canceled};
    }
    if (send_front(st, w))
      return {false, {}};
    if (w.taken != 0) {
      st.output_broken = true;
      return {true, io::error::io_failure};
    }
    return {true, io::error::no_buffer_space};
  }
  if (w.option() == io::write_option::flush_and_shutdown_write)
    return {true, shutdown_now(st)};
  return {true, {}};
}

// Moves the writes on from an event: ends the front while it can end, and submits its
// send otherwise. Resumes the ended writes' coroutines.
void pump_writes(exchange_state& st) noexcept {
  while (st.send_slot == nullptr && !st.writes.empty()) {
    io::lent_write& w = st.writes.front();
    const front_step step = step_front(st, w);
    if (!step.ends)
      return;
    io::write_list::erase(w);
    if (const std::coroutine_handle<> h = w.end(step.code))
      h.resume();
  }
}

// Ends the canceled writes behind the one sending (they have sent nothing), from an event.
void end_canceled_behind(exchange_state& st) noexcept {
  for (;;) {
    io::lent_write* found = nullptr;
    bool front = true;
    st.writes.for_each([&](io::lent_write& w) {
      const bool sending = front && st.send_slot != nullptr;
      front = false;
      if (found == nullptr && !sending && (w.stream_word & cancel_bit) && w.taken == 0)
        found = &w;
    });
    if (found == nullptr)
      return;
    io::write_list::erase(*found);
    // A resumed coroutine may change the list: search it again after each.
    if (const std::coroutine_handle<> h = found->end(io::error::canceled))
      h.resume();
  }
}

// Runs a completion handler's body with the state held, then frees it if it is done.
template <class Body>
void in_event(exchange_state* st, Body body) noexcept {
  ++st->in_event;
  body(*st);
  --st->in_event;
  maybe_free(st);
}

void on_recv(void* ctx, std::int64_t res) noexcept {
  in_event(static_cast<exchange_state*>(ctx), [res](exchange_state& st) {
    const std::uint32_t flags = st.recv_slot->flags;
    st.recv_slot = nullptr;
    if (flags & IORING_CQE_F_BUFFER) {
      vtr::lease got = st.bufs->take(static_cast<std::uint16_t>(flags >> IORING_CQE_BUFFER_SHIFT),
                                     res > 0 ? static_cast<std::uint32_t>(res) : 0);
      if (res > 0 && !st.closed)
        st.queued = std::move(got); // else it goes back to the ring here
    }
    if (res == 0) {
      st.eof = true;
    } else if (res == -ENOBUFS) {
      if (!st.closed && st.reader != nullptr && !st.read_canceled) {
        if (st.bufs->wait_for_buffer(st, st.recycled_seen)) {
          ++st.stats.buffer_waits;
          return;
        }
      }
    } else if (res < 0 && res != -ECANCELED) {
      st.read_failure = from_errno(static_cast<int>(-res));
    }
    if (const std::coroutine_handle<> h = serve_reader(st))
      h.resume();
  });
}

void on_send(void* ctx, std::int64_t res) noexcept {
  in_event(static_cast<exchange_state*>(ctx), [res](exchange_state& st) {
    st.send_slot = nullptr;
    VTR_ASSERT(!st.writes.empty());
    if (res > 0)
      st.writes.front().taken += static_cast<std::size_t>(res);
    else if (res < 0 && res != -ECANCELED)
      st.write_failure = from_errno(static_cast<int>(-res));
    pump_writes(st);
  });
}

void on_kick(void* ctx, std::int64_t) noexcept {
  in_event(static_cast<exchange_state*>(ctx), [](exchange_state& st) {
    st.kick_slot = nullptr;
    if (const std::coroutine_handle<> h = serve_reader(st))
      h.resume();
    end_canceled_behind(st);
    pump_writes(st);
  });
}

// buffer_waiter::retry: a buffer came back to the ring (from a lease's release: nothing
// may be resumed here).
void retry_recv(buffer_waiter* w) noexcept {
  auto& st = static_cast<exchange_state&>(*w);
  if (st.reader != nullptr && !st.read_canceled && !st.closed && post_recv(st))
    return;
  if (!kick(st)) // try again at the next buffer
    (void)st.bufs->wait_for_buffer(st, st.bufs->stats().recycled);
}

// Has what waits on `st` end from an event: a kick, or, with no slot free for one, the
// next buffer that comes back to the ring (retry_recv kicks then).
void end_from_event(exchange_state& st) noexcept {
  if (kick(st))
    buffer_ring::stop_waiting(st);
  else
    (void)st.bufs->wait_for_buffer(st, st.bufs->stats().recycled);
}

} // namespace

exchange_state* open_exchange(buffer_ring& buffers) {
  auto* st = new exchange_state;
  st->owner = &buffers.owner();
  st->bufs = &buffers;
  st->retry = &retry_recv;
  return st;
}

void close_exchange(exchange_state* st, bool reset) noexcept {
  if (st == nullptr || st->closed)
    return;
  st->closed = true;
  st->queued.reset();
  if (reset) {
    const ::linger now{.l_onoff = 1, .l_linger = 0};
    (void)::setsockopt(st->fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
  }
  st->owner->cancel_fd(st->fd); // the receive and the send end from their completions
  ::close(st->fd);
  st->fd = -1;
  const bool waits = (st->reader != nullptr && st->recv_slot == nullptr) ||
                     (!st->writes.empty() && st->send_slot == nullptr);
  if (waits)
    end_from_event(*st);
  else
    buffer_ring::stop_waiting(*st);
}

void release_exchange(exchange_state* st) noexcept {
  if (st == nullptr)
    return;
  close_exchange(st, false);
  st->handle_gone = true;
  maybe_free(st);
}

vtr::buffer_pool& exchange_buffers(exchange_state& st) noexcept { return st.bufs->source(); }

exchange_stats exchange_counts(const exchange_state* st) noexcept {
  return st != nullptr ? st->stats : exchange_stats{};
}

int exchange_fd(const exchange_state* st) noexcept { return st != nullptr ? st->fd : -1; }

void exchange_read_ops::issue(exchange_state& st, io::lease_read& op) {
  if (st.reader != nullptr)
    vtr::panic("uring::tcp_exchange_stream: a read was issued while another is outstanding");
  st.reader = &op;
  st.read_canceled = op.token().requested(); // canceled before the call: no receive
  // Ended now (await_ready then): no coroutine is resumed from inside the call.
  (void)serve_reader(st);
}

void exchange_read_ops::cancel(exchange_state& st, io::lease_read& op) noexcept {
  if (st.reader != &op)
    return;
  st.read_canceled = true;
  if (st.recv_slot != nullptr) {
    st.owner->cancel(*st.recv_slot); // its completion ends the read
    return;
  }
  end_from_event(st);
}

void exchange_write_ops::issue(exchange_state& st, io::lent_write& op) {
  if (st.closed || st.write_shut) {
    (void)op.end(io::error::closed);
    return;
  }
  if (st.write_failure != io::error{}) {
    (void)op.end(st.write_failure);
    return;
  }
  if (st.output_broken) {
    (void)op.end(io::error::connection_aborted);
    return;
  }
  if (op.token().requested()) { // canceled before the call: nothing is sent
    (void)op.end(io::error::canceled);
    return;
  }
  if (op.option() == io::write_option::flush_and_shutdown_write)
    st.write_shut = true;
  st.writes.push_back(op);
  // Behind another (the one sending, or ones a completion handler is still ending and
  // starting): it goes when it reaches the front.
  if (st.send_slot != nullptr || &st.writes.front() != &op)
    return;
  const front_step step = step_front(st, op);
  if (step.ends) {
    io::write_list::erase(op);
    (void)op.end(step.code);
  }
}

void exchange_write_ops::cancel(exchange_state& st, io::lent_write& op) noexcept {
  if (!op.linked())
    return;
  op.stream_word |= cancel_bit;
  if (&st.writes.front() == &op && st.send_slot != nullptr)
    st.owner->cancel(*st.send_slot); // its completion ends it
  else
    (void)kick(st);
}

} // namespace vtr::uring::detail

namespace vtr::uring {

tcp_exchange_stream::tcp_exchange_stream(tcp_stream&& from, buffer_ring& buffers)
    : st_(detail::open_exchange(buffers)) {
  st_->fd = from.release();
  if (st_->fd < 0) {
    st_->closed = true;
    detail::release_exchange(std::exchange(st_, nullptr));
    io::raise_failure(io::error::closed);
  }
}

} // namespace vtr::uring
