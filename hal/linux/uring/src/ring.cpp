#include <vtr/uring/ring.hpp>
#include <vtr/uring/ring_counts.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::uring {

namespace {
void* take_pages(void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); }
void give_pages(void*, void* memory, std::size_t bytes) noexcept {
  alloc::pages::deallocate(memory, bytes);
}
} // namespace

ring::ring() noexcept : ring(io::op_page_source{nullptr, &take_pages, &give_pages}) {}

time::instant monotonic_clock::now() const noexcept {
  ::timespec ts;
  ::clock_gettime(CLOCK_MONOTONIC, &ts);
  return time::instant{static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec};
}

io::error from_errno(int e) noexcept {
  switch (e) {
  case ECANCELED:
    return io::error::canceled;
  case ECONNRESET:
  case EPIPE:
    return io::error::connection_reset;
  case ECONNREFUSED:
    return io::error::connection_refused;
  case ECONNABORTED:
    return io::error::connection_aborted;
  case ETIMEDOUT:
  case ETIME:
    return io::error::timed_out;
  case ENOTCONN:
    return io::error::not_connected;
  case EISCONN:
    return io::error::already_connected;
  case EADDRINUSE:
    return io::error::address_in_use;
  case EADDRNOTAVAIL:
    return io::error::address_unavailable;
  case ENETUNREACH:
    return io::error::network_unreachable;
  case EHOSTUNREACH:
    return io::error::host_unreachable;
  case ENOBUFS:
  case ENOMEM:
  case EAGAIN:
    return io::error::no_buffer_space;
  case EMFILE:
  case ENFILE:
    return io::error::no_descriptors;
  case EMSGSIZE:
    return io::error::message_too_long;
  case EINVAL:
    return io::error::invalid_argument;
  case EBADF:
    return io::error::closed;
  case EOPNOTSUPP:
    return io::error::unsupported;
  default:
    return io::error::io_failure;
  }
}

namespace {
template <class T>
T* at(void* base, unsigned off) {
  return reinterpret_cast<T*>(static_cast<char*>(base) + off);
}
unsigned load_acquire(unsigned* p) {
  return std::atomic_ref<unsigned>(*p).load(std::memory_order_acquire);
}
void store_release(unsigned* p, unsigned v) {
  std::atomic_ref<unsigned>(*p).store(v, std::memory_order_release);
}

// The reason of the calls that are made while it lives (ring_counts.hpp).
#ifdef VTR_URING_COUNTS
constinit thread_local enter_reason reason_now = enter_reason::flush;
class because {
public:
  explicit because(enter_reason why) noexcept : before_(reason_now) { reason_now = why; }
  because(const because&) = delete;
  because& operator=(const because&) = delete;
  ~because() { reason_now = before_; }

private:
  enter_reason before_;
};
void count_enter() noexcept {
  ++counts_of_this_thread().enters[static_cast<std::size_t>(reason_now)];
}
void count_submitted(unsigned opcode) noexcept {
  ring_counts& counts = counts_of_this_thread();
  ++counts.submitted[static_cast<std::size_t>(reason_now)];
  ++counts.by_opcode[opcode % counted_opcodes];
}
inline constexpr bool counted = true;
#else
struct because {
  explicit constexpr because(enter_reason) noexcept {}
};
constexpr void count_enter() noexcept {}
[[maybe_unused]] constexpr void count_submitted(unsigned) noexcept {}
inline constexpr bool counted = false;
#endif
} // namespace

int ring::enter(unsigned to_submit, unsigned min_complete, unsigned flags, void* arg,
                std::size_t argsz) noexcept {
  ++stats_.enters;
  count_enter();
  if (hook_)
    if (const int h = hook_(hook_ctx_, to_submit, flags); h != enter_passthrough)
      return h;
  int r = static_cast<int>(
      ::syscall(__NR_io_uring_enter, fd_, to_submit, min_complete, flags, arg, argsz));
  return r < 0 ? -errno : r;
}

io::result<void> ring::init(unsigned entries, unsigned operations) noexcept {
  // TASKRUN_FLAG: the kernel sets IORING_SQ_TASKRUN when completions wait for the task to
  // enter, so poll() enters only then (it entered on every pass with anything in flight).
  const std::uint32_t attempts[] = {IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN |
                                        IORING_SETUP_TASKRUN_FLAG,
                                    IORING_SETUP_COOP_TASKRUN | IORING_SETUP_TASKRUN_FLAG, 0};
  ::io_uring_params p{};
  for (std::uint32_t flags : attempts) {
    std::memset(&p, 0, sizeof p);
    p.flags = flags | IORING_SETUP_SUBMIT_ALL;
    // Twice the operations expected in flight (with cancels; linked pairs and zero-copy
    // sends have two CQEs each, so they can exceed it: NODROP keeps the excess), and never
    // fewer than the submission queue (the kernel refuses a smaller CQ).
    const std::uint64_t wanted =
        std::max<std::uint64_t>(std::uint64_t{operations} * 2, std::uint64_t{entries} * 2);
    p.cq_entries =
        static_cast<std::uint32_t>(std::bit_ceil(std::min<std::uint64_t>(wanted, max_completions)));
    p.flags |= IORING_SETUP_CQSIZE;
    fd_ = static_cast<int>(::syscall(__NR_io_uring_setup, entries, &p));
    if (fd_ >= 0) {
      setup_flags_ = p.flags;
      break;
    }
  }
  if (fd_ < 0)
    return std::unexpected(from_errno(errno));
  features_ = p.features;
  if (!(features_ & IORING_FEAT_SINGLE_MMAP) || !(features_ & IORING_FEAT_EXT_ARG) ||
      !(features_ & IORING_FEAT_NODROP))
    return std::unexpected(io::error::unsupported);

  sq_map_size_ = p.sq_off.array + p.sq_entries * sizeof(unsigned);
  cq_map_size_ = p.cq_off.cqes + p.cq_entries * sizeof(::io_uring_cqe);
  std::size_t ring_size = sq_map_size_ > cq_map_size_ ? sq_map_size_ : cq_map_size_;
  void* map = ::mmap(nullptr, ring_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd_,
                     IORING_OFF_SQ_RING);
  if (map == MAP_FAILED) // sq_map_ stays null: the destructor unmaps only what was mapped
    return std::unexpected(from_errno(errno));
  sq_map_ = map;
  sq_map_size_ = ring_size;
  cq_map_ = sq_map_;
  sqes_size_ = p.sq_entries * sizeof(::io_uring_sqe);
  void* sqes = ::mmap(nullptr, sqes_size_, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd_,
                      IORING_OFF_SQES);
  if (sqes == MAP_FAILED)
    return std::unexpected(from_errno(errno));
  sqes_ = static_cast<::io_uring_sqe*>(sqes);

  sq_head_ = at<unsigned>(sq_map_, p.sq_off.head);
  sq_tail_ = at<unsigned>(sq_map_, p.sq_off.tail);
  sq_mask_ = at<unsigned>(sq_map_, p.sq_off.ring_mask);
  sq_array_ = at<unsigned>(sq_map_, p.sq_off.array);
  sq_flags_ = at<unsigned>(sq_map_, p.sq_off.flags);
  sq_entries_ = p.sq_entries;
  cq_head_ = at<unsigned>(cq_map_, p.cq_off.head);
  cq_tail_ = at<unsigned>(cq_map_, p.cq_off.tail);
  cq_mask_ = at<unsigned>(cq_map_, p.cq_off.ring_mask);
  cqes_ = at<::io_uring_cqe>(cq_map_, p.cq_off.cqes);
  local_tail_ = *sq_tail_;

  // Probe supported opcodes.
  alignas(::io_uring_probe) unsigned char
      probe_buf[sizeof(::io_uring_probe) + 256 * sizeof(::io_uring_probe_op)]{};
  auto* probe = reinterpret_cast<::io_uring_probe*>(probe_buf);
  auto* probe_ops = reinterpret_cast<::io_uring_probe_op*>(probe_buf + sizeof(::io_uring_probe));
  if (::syscall(__NR_io_uring_register, fd_, IORING_REGISTER_PROBE, probe, 256) == 0) {
    for (unsigned i = 0; i < probe->ops_len && i < 256; ++i)
      if (probe_ops[i].flags & IO_URING_OP_SUPPORTED)
        ops_[probe_ops[i].op / 64] |= std::uint64_t{1} << (probe_ops[i].op % 64);
  }
  for (unsigned op :
       {IORING_OP_RECV, IORING_OP_SEND, IORING_OP_RECVMSG, IORING_OP_SENDMSG, IORING_OP_ACCEPT,
        IORING_OP_CONNECT, IORING_OP_READ, IORING_OP_WRITE, IORING_OP_ASYNC_CANCEL})
    if (!op_supported(op))
      return std::unexpected(io::error::unsupported);
  return {};
}

ring::~ring() {
  if (fd_ >= 0) {
    // Cancel everything still in flight and wait for terminal completions, so the kernel
    // never writes into buffers after the ring (and its slots) are gone.
    table_.for_each_live([this](table_type::slot& s) {
      if (s.state == io::slot_state::pending || s.state == io::slot_state::abandoned)
        cancel(s);
    });
    while (table_.in_use() > 0 || pending_internal_ > 0) {
      // Completed-but-unclaimed slots belong to live awaiters; nothing more to wait for.
      bool waiting = false;
      table_.for_each_live(
          [&](table_type::slot& s) { waiting |= s.state != io::slot_state::completed; });
      if (!waiting && pending_internal_ == 0)
        break;
      wait(time::instant::max()); // sends deferred cancels and submissions too
    }
  }
  if (sqes_)
    ::munmap(sqes_, sqes_size_);
  if (sq_map_)
    ::munmap(sq_map_, sq_map_size_);
  if (fd_ >= 0)
    ::close(fd_);
  if (fds_ != nullptr)
    pages_.give(pages_.ctx, fds_, fds_size_ * sizeof(fd_ops));
}

int ring::register_resource(unsigned opcode, void* arg, unsigned count) noexcept {
  const long r = ::syscall(__NR_io_uring_register, fd_, opcode, arg, count);
  return r < 0 ? -errno : static_cast<int>(r);
}

bool ring::reserve_sqes(unsigned n) noexcept {
  if (local_tail_ - load_acquire(sq_head_) + n > sq_entries_) {
    [[maybe_unused]] const because full(enter_reason::full);
    flush();
  }
  return local_tail_ - load_acquire(sq_head_) + n <= sq_entries_;
}

::io_uring_sqe* ring::sqe() noexcept {
  if (local_tail_ - load_acquire(sq_head_) >= sq_entries_) {
    [[maybe_unused]] const because full(enter_reason::full);
    flush();
    if (local_tail_ - load_acquire(sq_head_) >= sq_entries_)
      return nullptr;
  }
  unsigned idx = local_tail_ & *sq_mask_;
  ::io_uring_sqe* e = &sqes_[idx];
  std::memset(e, 0, sizeof *e);
  sq_array_[idx] = idx;
  ++local_tail_;
  ++unsubmitted_;
  ++stats_.sqes;
  return e;
}

bool ring::taken(int r) noexcept {
  if (r > 0) {
    if constexpr (counted) // they stay readable until their places are taken again
      for (unsigned i = 0; i < std::min(unsubmitted_, static_cast<unsigned>(r)); ++i)
        count_submitted(sqes_[(local_tail_ - unsubmitted_ + i) & *sq_mask_].opcode);
    unsubmitted_ -= std::min(unsubmitted_, static_cast<unsigned>(r));
    return true;
  }
  if (r == -EINTR)
    return true;
  if (r == 0 || r == -EAGAIN || r == -EBUSY) {
    // Out of kernel resources, or the CQ overflowed (it drains when completions are
    // reaped): the SQEs stay published and go with the next poll() or wait().
    ++stats_.submits_deferred;
    return false;
  }
  // EBADF, EFAULT, EINVAL...: the ring itself is unusable, and operations already in the
  // kernel may still write into their buffers, so they cannot be failed and reused.
  static char message[64];
  std::snprintf(message, sizeof message, "io_uring_enter failed: errno %d", -r);
  panic(message);
}

void ring::flush() noexcept {
  if (!unsubmitted_)
    return;
  store_release(sq_tail_, local_tail_);
  // GETEVENTS with no minimum also runs deferred task work: completions are posted (not
  // reaped: flush() resumes nothing) by the call that submits anyway.
  const unsigned flags = (setup_flags_ & IORING_SETUP_DEFER_TASKRUN) ? IORING_ENTER_GETEVENTS : 0u;
  while (unsubmitted_ && taken(enter(unsubmitted_, 0, flags, nullptr, 0))) {
  }
}

bool ring::submit_cancel(table_type::slot& s) noexcept {
  ::io_uring_sqe* e = sqe();
  if (!e)
    return false;
  e->opcode = IORING_OP_ASYNC_CANCEL;
  e->addr = table_.id_of(s).pack();
  e->user_data = internal_tag;
  ++pending_internal_;
  ++stats_.cancels;
  return true;
}

void ring::cancel(table_type::slot& s) noexcept {
  s.payload.cancel_asked = true;
  if (submit_cancel(s))
    return;
  // An operation that would never complete on its own (a receive on an idle socket) must
  // still be canceled, or its slot and buffer are never reclaimed.
  s.payload.cancel_wanted = true;
  cancels_deferred_ = true;
  ++stats_.cancels_deferred;
}

void ring::retry_cancels() noexcept {
  if (!cancels_deferred_)
    return;
  cancels_deferred_ = false;
  table_.for_each_live([this](table_type::slot& s) {
    if (!s.payload.cancel_wanted)
      return;
    if (s.state != io::slot_state::pending && s.state != io::slot_state::abandoned) {
      s.payload.cancel_wanted = false; // completed meanwhile
      return;
    }
    if (submit_cancel(s))
      s.payload.cancel_wanted = false;
    else
      cancels_deferred_ = true;
  });
}

bool ring::grow_fds(int fd) noexcept {
  std::uint32_t size = fds_size_ == 0 ? 64 : fds_size_;
  while (size <= static_cast<std::uint32_t>(fd))
    size *= 2;
  void* memory = pages_.take(pages_.ctx, size * sizeof(fd_ops));
  if (memory == nullptr)
    return false;
  auto* grown = static_cast<fd_ops*>(memory);
  for (std::uint32_t i = 0; i < size; ++i)
    ::new (static_cast<void*>(grown + i)) fd_ops(i < fds_size_ ? fds_[i] : fd_ops{});
  if (fds_ != nullptr)
    pages_.give(pages_.ctx, fds_, fds_size_ * sizeof(fd_ops));
  fds_ = grown;
  fds_size_ = size;
  return true;
}

bool ring::track(table_type::slot& s, int fd) noexcept {
  if (s.payload.on_fd) { // a linked pair's second SQE: the same descriptor
    VTR_ASSERT(s.payload.fd == fd);
    return true;
  }
  if (fd < 0)
    return true; // no descriptor (none of the operations here has one): nothing to close
  if (static_cast<std::uint32_t>(fd) >= fds_size_ && !grow_fds(fd))
    return false;
  fd_ops& f = fds_[fd];
  VTR_ASSERT(!f.close_pending); // the number is not reused before its close
  s.payload.fd = fd;
  s.payload.on_fd = true;
  s.payload.fd_prev = nullptr;
  s.payload.fd_next = f.head;
  if (f.head != nullptr)
    f.head->payload.fd_prev = &s;
  f.head = &s;
  return true;
}

void ring::untrack(table_type::slot& s) noexcept {
  if (!s.payload.on_fd)
    return;
  fd_ops& f = fds_[s.payload.fd];
  if (s.payload.fd_prev != nullptr)
    s.payload.fd_prev->payload.fd_next = s.payload.fd_next;
  else
    f.head = s.payload.fd_next;
  if (s.payload.fd_next != nullptr)
    s.payload.fd_next->payload.fd_prev = s.payload.fd_prev;
  s.payload.on_fd = false;
  s.payload.fd_prev = s.payload.fd_next = nullptr;
}

void ring::close_fd(int fd) noexcept {
  // Each of the descriptor's operations is canceled by its own key, not by descriptor
  // number: a cancel by number that is not yet submitted (enter failed with EBUSY or
  // EAGAIN) would be resolved by the kernel later, possibly against a new socket that took
  // the number. A cancel that finds the SQ full is deferred (retry_cancels).
  if (fd < 0)
    return;
  table_type::slot* s = static_cast<std::uint32_t>(fd) < fds_size_ ? fds_[fd].head : nullptr;
  [[maybe_unused]] const because closing(enter_reason::close);
  if (s == nullptr) {
    flush(); // an operation that is not tracked (a TAP's transmit) can be on the ring
    close_now(fd);
    return;
  }
  fds_[fd].close_pending = true;
  for (; s != nullptr; s = s->payload.fd_next) {
    s->payload.fd_closed = true;
    cancel(*s);
  }
  flush();
}

void ring::end_on_fd(table_type::slot& s) noexcept {
  const int fd = s.payload.fd;
  untrack(s);
  fd_ops& f = fds_[fd];
  if (f.head == nullptr && f.close_pending) {
    f.close_pending = false;
    close_now(fd);
  }
}

void ring::note_lost(const table_type::slot& s, std::int32_t res) noexcept {
  if (!s.payload.on_fd || s.payload.fd_closed)
    return;
  // Not EPIPE: it comes after one of these, or after the peer's end, when nothing was lost.
  if (res == -ECONNRESET || res == -ETIMEDOUT || res == -EHOSTUNREACH || res == -ENETUNREACH)
    fds_[s.payload.fd].lost = from_errno(-res);
}

void ring::close_now(int fd) noexcept {
  if (static_cast<std::uint32_t>(fd) < fds_size_)
    fds_[fd].lost = {}; // the number's next socket is another connection
  ::close(fd);
  freed_.request_cancel(); // wakes each wait registered for a free descriptor, once
  freed_.reset();
}

bool ring::reap() noexcept {
  bool any = false;
  for (;;) {
    unsigned head = *cq_head_;
    if (head == load_acquire(cq_tail_))
      break;
    ::io_uring_cqe c = cqes_[head & *cq_mask_];
    store_release(cq_head_, head + 1); // free the entry before running any continuation
    ++stats_.cqes;
    any = true;
    if (c.user_data == internal_tag) {
      --pending_internal_;
      continue;
    }
    io::op_id id = io::op_id::unpack(c.user_data);
    auto* op = table_.lookup(id);
    if (c.res < 0 && op) // also of a write that nobody awaits any more
      note_lost(*op, c.res);
    if (op && op->payload.link_cqes > 0) { // the head of a linked pair: not terminal yet
      --op->payload.link_cqes;
      op->payload.link_res = c.res;
      continue;
    }
    if (op && op->payload.zero_copy) {
      if (c.flags & IORING_CQE_F_MORE) {
        // The send's result: the caller resumes with it now (a send canceled while the
        // peer does not read must not wait for an acknowledgement that never comes), and
        // the slot keeps the buffer until the notification says the kernel is done.
        op->payload.link_res = c.res;
        if (auto h = table_.complete_retained(id, c.res, c.flags))
          h.resume();
        continue;
      }
      if (c.flags & IORING_CQE_F_NOTIF) // released: terminal, with the send's result
        c.res = static_cast<std::int32_t>(op->payload.link_res);
      // (a first CQE without F_MORE: no notification follows; terminal as it is)
    }
    // A multishot request's completion but its last: the slot stays pending and on its
    // descriptor's list, the owner's hook taking each result (multishot.hpp).
    const bool more = op && op->payload.multishot && (c.flags & IORING_CQE_F_MORE);
    if (op && op->payload.on_terminal) {
      op->flags = c.flags;
      op->payload.on_terminal(op->payload.ctx, c.res);
    }
    if (more) {
      if (auto h = table_.more(id))
        h.resume();
      continue;
    }
    // After on_terminal, which may resume a coroutine that closes this descriptor: the
    // slot is still on the descriptor's list then, so close_fd waits for it.
    if (op && op->payload.on_fd)
      end_on_fd(*op);
    if (auto h = table_.complete(id, c.res, c.flags))
      h.resume();
  }
  return any;
}

// Deferred task work (completions not yet posted) or an overflowed CQ: entering posts
// them. DEFER_TASKRUN is only set with TASKRUN_FLAG (init), so the kernel says when; the
// flag test is a guard. On the COOP_TASKRUN fallback (no DEFER_TASKRUN) poll never enters
// for them: completions are posted by the kernel's task work when the thread next enters
// or returns to user space (wait() does), which can add latency to a busy loop.
bool ring::completions_wait() const noexcept {
  return (setup_flags_ & IORING_SETUP_DEFER_TASKRUN) && (table_.in_use() || pending_internal_) &&
         (!(setup_flags_ & IORING_SETUP_TASKRUN_FLAG) ||
          (load_acquire(sq_flags_) & (IORING_SQ_TASKRUN | IORING_SQ_CQ_OVERFLOW)));
}

bool ring::poll() noexcept {
  retry_cancels();
  if (may_leave_ && !completions_wait()) {
    // The sleep that probably follows takes them along, and if none does, the next poll.
    may_leave_ = unsubmitted_ == 0;
  } else {
    [[maybe_unused]] const because pass(enter_reason::poll);
    flush();
  }
  if (completions_wait()) {
    [[maybe_unused]] const because completions(enter_reason::completed);
    enter(0, 0, IORING_ENTER_GETEVENTS, nullptr, 0);
  }
  return reap();
}

void ring::wait(time::instant deadline) noexcept {
  retry_cancels();
  may_leave_ = unsubmitted_ == 0; // what waits since before this call goes now, or in the next poll
  if (reap())
    return;
  sleep(deadline);
  may_leave_ = unsubmitted_ == 0; // not what the kernel had no room for
  reap();
}

void ring::sleep(time::instant deadline) noexcept {
  [[maybe_unused]] const because asleep(enter_reason::sleep);
  bool room = true;
  for (;;) {
    // Submissions or cancels that the kernel has no room for are retried at a bounded rate,
    // not in a spin.
    if (!room || cancels_deferred_)
      deadline = std::min(deadline, monotonic_clock{}.now() + time::milliseconds(1));
    ::__kernel_timespec ts{};
    ::io_uring_getevents_arg arg{};
    arg.sigmask = 0;
    arg.sigmask_sz = _NSIG / 8;
    if (deadline != time::instant::max()) {
      const time::duration d = deadline - monotonic_clock{}.now();
      if (d.ns <= 0) {
        poll(); // submits: may_leave_ is false when there is anything
        return;
      }
      ts.tv_sec = d.ns / 1'000'000'000;
      ts.tv_nsec = d.ns % 1'000'000'000;
      arg.ts = reinterpret_cast<std::uint64_t>(&ts);
    }
    // One call submits and sleeps. It returns how many operations it took, whatever ended the
    // sleep; one that took fewer than it was given did not sleep (uring_kernel_test).
    const unsigned with = room ? unsubmitted_ : 0;
    store_release(sq_tail_, local_tail_);
    const int r = enter(with, 1, IORING_ENTER_GETEVENTS | IORING_ENTER_EXT_ARG, &arg, sizeof arg);
    if (with == 0)
      return;
    room = taken(r);
    if (unsubmitted_ == 0)
      return;
  }
}

// --- transfer operations -------------------------------------------------------------

transfer_ops::result_type transfer_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

namespace {
void commit_on_terminal(void* ctx, std::int64_t res) noexcept {
  // ctx is the slot's lease: commit received bytes before the awaiter sees them, even if
  // the awaiter is gone (then the lease is released right after).
  if (res > 0)
    static_cast<vtr::lease*>(ctx)->commit(static_cast<std::uint32_t>(res));
}
} // namespace

io::result<bool> recv_ops::submit(ring& r, table_type::slot& s, const int& fd) noexcept {
  if (s.buffer.spare().empty()) // decision 0096 R10: nowhere to read into
    return std::unexpected(io::error::invalid_argument);
  auto e = prep(r, s, IORING_OP_RECV, fd);
  if (!e)
    return std::unexpected(e.error());
  auto spare = s.buffer.spare();
  (*e)->addr = reinterpret_cast<std::uint64_t>(spare.data());
  (*e)->len = static_cast<std::uint32_t>(spare.size());
  s.payload.on_terminal = &commit_on_terminal;
  s.payload.ctx = &s.buffer;
  return false;
}

recv_ops::result_type recv_ops::finish(ring& owner, table_type::slot& slot) noexcept {
  if (slot.result == 0)
    if (const io::error lost = owner.lost(slot.payload.fd); lost != io::error{})
      return {std::unexpected(lost), std::move(slot.buffer)};
  return transfer_ops::finish(owner, slot);
}

io::result<bool> read_ops::submit(ring& r, table_type::slot& s, const int& fd) noexcept {
  auto e = prep(r, s, IORING_OP_READ, fd);
  if (!e)
    return std::unexpected(e.error());
  auto spare = s.buffer.spare();
  (*e)->addr = reinterpret_cast<std::uint64_t>(spare.data());
  (*e)->len = static_cast<std::uint32_t>(spare.size());
  (*e)->off = ~std::uint64_t{0};
  s.payload.on_terminal = &commit_on_terminal;
  s.payload.ctx = &s.buffer;
  return false;
}

namespace {
// One send, or (io::end) a whole-region send with a shutdown linked after
// it. Both SQEs carry the slot's key; the reaper records the send's CQE and completes the
// slot with the shutdown's.
io::result<bool> submit_send(ring& r, ring::table_type::slot& s, const send_params& p,
                             bool whole) noexcept {
  if (p.shut) // decision 0096 R10: a write after the shutdown is a state conflict
    return std::unexpected(io::error::closed);
  const bool shutdown = p.o.ends();
  s.payload.linked = false;
  s.payload.link_cqes = 0;
  if (s.buffer.bytes().empty() && !shutdown) {
    // A flush of no bytes: each write before it ended when the kernel had its bytes.
    s.payload.zero_copy = false;
    s.result = 0;
    return true;
  }
  // Zero copy: whole-region owned sends only (the lease lives until the notification), not
  // with a linked shutdown, and only where the kernel has it (else an ordinary send).
  const bool zc = p.zero_copy && whole && !shutdown && r.op_supported(IORING_OP_SEND_ZC);
  s.payload.zero_copy = zc;
  if (shutdown) {
    if (!r.op_supported(IORING_OP_SHUTDOWN))
      return std::unexpected(io::error::unsupported);
    if (!r.reserve_sqes(2))
      return std::unexpected(io::error::no_buffer_space);
  }
  auto e = ops_base::prep(r, s, zc ? IORING_OP_SEND_ZC : IORING_OP_SEND, p.fd);
  if (e && zc)
    r.count_zero_copy();
  if (!e)
    return std::unexpected(e.error());
  auto b = s.buffer.bytes();
  (*e)->addr = reinterpret_cast<std::uint64_t>(b.data());
  (*e)->len = static_cast<std::uint32_t>(b.size());
  (*e)->msg_flags = MSG_NOSIGNAL | (whole || shutdown ? MSG_WAITALL : 0);
  if (shutdown) {
    (*e)->flags = IOSQE_IO_LINK;
    auto sh = ops_base::prep(r, s, IORING_OP_SHUTDOWN, p.fd); // reserved: cannot fail
    (*sh)->len = SHUT_WR;
    s.payload.linked = true;
    s.payload.link_cqes = 1;
    if (p.shut_on_submit)
      *p.shut_on_submit = true;
  }
  if (p.o.level() == io::flush)
    r.flush();
  return false;
}

// What a send cut short reports: canceled when the caller asked for a cancel (a value),
// io_failure otherwise.
io::error short_send(const ring::table_type::slot& s) noexcept {
  return s.payload.cancel_asked ? io::error::canceled : io::error::io_failure;
}

// The send's result, then for a linked pair the shutdown's: the first failure wins, and a
// short send (the shutdown canceled after it) is short_send's, as for send_all_ops.
// A zero-copy send completed before its notification keeps its buffer in the slot (the
// kernel may still read it): the caller gets an empty lease, on error too, and the slot
// releases the buffer at the notification (the stream is not resumable after an error
// anyway; io::owned_write_stream).
transfer_ops::result_type finish_send(ring::table_type::slot& s) noexcept {
  if (!s.payload.linked) {
    vtr::lease back = s.retained ? vtr::lease{} : std::move(s.buffer);
    if (s.result < 0)
      return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(back)};
    return {static_cast<std::size_t>(s.result), std::move(back)};
  }
  const std::int64_t sent = s.payload.link_res;
  if (sent < 0)
    return {std::unexpected(from_errno(static_cast<int>(-sent))), std::move(s.buffer)};
  if (static_cast<std::size_t>(sent) != s.buffer.size())
    return {std::unexpected(short_send(s)), std::move(s.buffer)};
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  return {static_cast<std::size_t>(sent), std::move(s.buffer)};
}
} // namespace

io::result<bool> send_all_ops::submit(ring& r, table_type::slot& s, const send_params& p) noexcept {
  return submit_send(r, s, p, true);
}

send_all_ops::result_type send_all_ops::finish(ring&, table_type::slot& s) noexcept {
  const std::size_t want = s.buffer.size();
  auto c = finish_send(s);
  if (!c.status)
    return c;
  if (*c.status != want)
    return {std::unexpected(short_send(s)), std::move(c.buffer)};
  c.buffer.reset();
  return c;
}

io::result<bool> send_ops::submit(ring& r, table_type::slot& s, const send_params& p) noexcept {
  return submit_send(r, s, p, false);
}

send_ops::result_type send_ops::finish(ring&, table_type::slot& s) noexcept {
  return finish_send(s);
}

io::result<bool> gather_send_ops::submit(ring& r, table_type::slot& s,
                                         const send_params& p) noexcept {
  if (p.shut) // as submit_send
    return std::unexpected(io::error::closed);
  const bool shutdown = p.o.ends();
  s.payload.linked = false;
  s.payload.link_cqes = 0;
  s.payload.zero_copy = false;
  if (shutdown) {
    if (!r.op_supported(IORING_OP_SHUTDOWN))
      return std::unexpected(io::error::unsupported);
    if (!r.reserve_sqes(2))
      return std::unexpected(io::error::no_buffer_space);
  }
  // The iovecs go in the table's scratch: the lease is the slot's until the end.
  const io::gather::table t = io::gather::read(s.buffer);
  const auto scratch = io::gather::scratch(s.buffer);
  void* at = scratch.data();
  std::size_t space = scratch.size();
  void* base = std::align(alignof(::iovec), sizeof(::iovec) * io::gather::max_ranges, at, space);
  if (!base)
    return std::unexpected(io::error::invalid_argument);
  auto* iov = static_cast<::iovec*>(base);
  std::size_t n = 0;
  for (std::uint32_t i = t.first; i < t.count; ++i)
    if (t.r[i].size > 0)
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the kernel only reads it
      ::new (static_cast<void*>(iov + n++))::iovec{const_cast<std::byte*>(t.r[i].data),
                                                   t.r[i].size};
  auto e = ops_base::prep(r, s, IORING_OP_SENDMSG, p.fd);
  if (!e)
    return std::unexpected(e.error());
  auto& m = s.payload.msg;
  m = {};
  m.msg_iov = iov;
  m.msg_iovlen = n;
  (*e)->addr = reinterpret_cast<std::uint64_t>(&m);
  (*e)->len = 1;
  (*e)->msg_flags = MSG_NOSIGNAL | (shutdown ? MSG_WAITALL : 0);
  if (shutdown) {
    (*e)->flags = IOSQE_IO_LINK;
    auto sh = ops_base::prep(r, s, IORING_OP_SHUTDOWN, p.fd); // reserved: cannot fail
    (*sh)->len = SHUT_WR;
    s.payload.linked = true;
    s.payload.link_cqes = 1;
    if (p.shut_on_submit)
      *p.shut_on_submit = true;
  }
  if (p.o.level() == io::flush)
    r.flush();
  return false;
}

gather_send_ops::result_type gather_send_ops::finish(ring&, table_type::slot& s) noexcept {
  if (!s.payload.linked) {
    if (s.result < 0)
      return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
    return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
  }
  const std::int64_t sent = s.payload.link_res;
  if (sent < 0)
    return {std::unexpected(from_errno(static_cast<int>(-sent))), std::move(s.buffer)};
  if (static_cast<std::size_t>(sent) != io::gather::remaining(s.buffer))
    return {std::unexpected(short_send(s)), std::move(s.buffer)};
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  return {static_cast<std::size_t>(sent), std::move(s.buffer)};
}

} // namespace vtr::uring
