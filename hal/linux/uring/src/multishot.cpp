// multishot.hpp's queue: the request's submission, its completions and the queue's memory.
#include <vtr/core/panic.hpp>
#include <vtr/uring/multishot.hpp>

#include <cerrno>
#include <new>
#include <sys/socket.h>
#include <unistd.h>

namespace vtr::uring {

namespace {
// The queue's first room, in descriptors (a 1 KiB run), before it doubles toward the limit.
constexpr std::uint32_t first_capacity = 256;
} // namespace

multishot_queue* multishot_queue::create(ring& owner, int fd, std::uint32_t limit) noexcept {
  return new (std::nothrow) multishot_queue(owner, fd, limit == 0 ? 1 : limit);
}

multishot_queue::~multishot_queue() {
  for (std::uint32_t i = 0; i < stats_.queued; ++i)
    ::close(queue_[(head_ + i) % capacity_]);
  if (queue_ != nullptr) {
    const io::op_page_source pages = ring_->pages();
    pages.give(pages.ctx, queue_, capacity_ * sizeof(int));
  }
}

bool multishot_queue::ready() const noexcept {
  return stats_.queued != 0 || ended_ != 0 ||
         (slot_ != nullptr && slot_->state == io::slot_state::completed);
}

io::result<void> multishot_queue::suspend(std::coroutine_handle<> waiter) noexcept {
  VTR_ASSERT(!waiting_); // one accept at a time
  if (closed_)
    return std::unexpected(io::error::closed);
  if (slot_ == nullptr) {
    ring::table_type::slot* s = ring_->table().allocate();
    if (s == nullptr)
      return std::unexpected(io::error::no_buffer_space);
    auto e = ops_base::prep(*ring_, *s, IORING_OP_ACCEPT, fd_);
    if (!e) {
      ring_->table().release(*s);
      return std::unexpected(e.error());
    }
    (*e)->ioprio = IORING_ACCEPT_MULTISHOT;
    (*e)->accept_flags = SOCK_CLOEXEC;
    s->payload.multishot = true;
    s->payload.on_terminal = &on_completion;
    s->payload.ctx = this;
    slot_ = s;
    ++stats_.submissions;
  }
  slot_->waiter = waiter;
  waiting_ = true;
  return {};
}

io::result<int> multishot_queue::take() noexcept {
  waiting_ = false;
  if (slot_ != nullptr && slot_->state == io::slot_state::completed)
    end_slot();
  if (stats_.queued != 0) {
    const int fd = queue_[head_];
    head_ = (head_ + 1) % capacity_;
    --stats_.queued;
    // The queue itself held descriptors when the request found none, and gives them back from
    // here on: whether one is free is asked anew. The old answer after the last of them would
    // make a server wait for a close that has already happened.
    if (ended_ == EMFILE || ended_ == ENFILE)
      ended_ = 0;
    return fd;
  }
  io::error code = io::error::no_buffer_space; // resumed for a connection that was closed
  if (ended_ != 0) {
    code = ended_ == ECANCELED ? (closed_ ? io::error::closed : io::error::canceled)
                               : from_errno(ended_);
    ended_ = 0;
  } else if (closed_) {
    code = io::error::closed;
  }
  destroy_if_done();
  return std::unexpected(code);
}

void multishot_queue::cancel() noexcept {
  if (slot_ != nullptr && slot_->state == io::slot_state::pending)
    ring_->cancel(*slot_);
}

void multishot_queue::forget() noexcept {
  waiting_ = false;
  if (slot_ != nullptr && slot_->state == io::slot_state::pending)
    slot_->waiter = {};
  if (closed_)
    drop_slot();
  destroy_if_done();
}

void multishot_queue::close() noexcept {
  closed_ = true;
  // With an accept waiting, it resumes at the request's last completion (which the ring's
  // close of the descriptor causes) and frees the queue.
  if (!waiting_)
    drop_slot();
  destroy_if_done();
}

void multishot_queue::drop_slot() noexcept {
  if (slot_ == nullptr)
    return;
  if (slot_->state == io::slot_state::completed) {
    end_slot();
    return;
  }
  // In the kernel, no one to resume: its last completion frees the slot, and a connection
  // it completes meanwhile is closed (on_completion with no queue).
  slot_->payload.ctx = nullptr;
  ring_->table().abandon(*slot_);
  slot_ = nullptr;
}

void multishot_queue::on_completion(void* ctx, std::int64_t res) noexcept {
  auto* self = static_cast<multishot_queue*>(ctx);
  if (self == nullptr) { // abandoned (the listener closed): nothing keeps the connection
    if (res >= 0)
      ::close(static_cast<int>(res));
    return;
  }
  const bool more = (self->slot_->flags & IORING_CQE_F_MORE) != 0;
  if (res >= 0) {
    ++self->stats_.accepted;
    self->push(static_cast<int>(res));
  } else if (!more) {
    self->ended_ = static_cast<int>(-res);
  }
}

void multishot_queue::push(int fd) noexcept {
  if (closed_ || stats_.queued == limit_) {
    ++stats_.overflow;
    ::close(fd);
    return;
  }
  if (stats_.queued == capacity_ && !grow()) {
    ++stats_.refused;
    ::close(fd);
    return;
  }
  queue_[(head_ + stats_.queued) % capacity_] = fd;
  if (++stats_.queued > stats_.queue_peak)
    stats_.queue_peak = stats_.queued;
}

bool multishot_queue::grow() noexcept {
  std::uint32_t capacity = capacity_ == 0 ? first_capacity : capacity_ * 2;
  if (capacity > limit_)
    capacity = limit_;
  const io::op_page_source pages = ring_->pages();
  void* memory = pages.take(pages.ctx, capacity * sizeof(int));
  if (memory == nullptr)
    return false;
  auto* grown = static_cast<int*>(memory);
  for (std::uint32_t i = 0; i < stats_.queued; ++i)
    grown[i] = queue_[(head_ + i) % capacity_];
  if (queue_ != nullptr)
    pages.give(pages.ctx, queue_, capacity_ * sizeof(int));
  queue_ = grown;
  capacity_ = capacity;
  head_ = 0;
  return true;
}

void multishot_queue::end_slot() noexcept {
  ring_->table().finish_slot(*slot_);
  slot_ = nullptr;
}

void multishot_queue::destroy_if_done() noexcept {
  if (closed_ && !waiting_ && slot_ == nullptr)
    delete this;
}

} // namespace vtr::uring
