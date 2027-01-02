// Native io_uring backend (decision 0017): raw syscalls and mmapped rings, no liburing.
//
// A ring is an io::blocking_event_source: poll() submits queued SQEs and reaps CQEs,
// wait(deadline) blocks in io_uring_enter until a completion or the deadline. Every
// operation lives in the ring's op_table (see vtr/io/op_table.hpp); CQE user_data is the
// packed op_id, so completions for abandoned or reused slots are recognised. The ring is
// single-issuer: use it from one thread. It does not depend on the executor; any loop that
// calls poll()/wait() can drive it.
//
// Lifetime: destroying an initialized ring cancels every operation in flight and blocks
// until the kernel has finished with their buffers. Sources: io_uring(7),
// io_uring_setup(2), io_uring_enter(2) and the kernel's include/uapi/linux/io_uring.h.
#pragma once

#include <array>
#include <cstdint>
#include <linux/io_uring.h>
#include <netinet/in.h>
#include <span>
#include <sys/socket.h>
#include <sys/uio.h>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/growing_op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::uring {

// CLOCK_MONOTONIC as a vtr::time::clock. Ring deadlines are on this clock.
struct monotonic_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<monotonic_clock>);

struct op_payload;

// Per-operation kernel-visible state, kept in the slot so it outlives abandoned callers.
struct op_payload {
  int fd = -1; // the descriptor the operation was submitted on (prep sets it)
  // Set by close_fd, cleared by prep: the operation was canceled because its descriptor
  // is being closed, so a policy may report closed rather than canceled.
  bool fd_closed = false;
  // Set by prep, cleared at the terminal completion: the slot is on its descriptor's list
  // of operations in the kernel (fd_prev and fd_next link it; ring::close_fd walks it).
  bool on_fd = false;
  // Set by a multishot submission (multishot.hpp), cleared by release: a CQE flagged
  // IORING_CQE_F_MORE is not the slot's last (on_terminal runs for each, then
  // io::op_table_base::more), so the slot stays pending and on its descriptor's list.
  bool multishot = false;
  io::growing_op_slot<op_payload>* fd_prev = nullptr;
  io::growing_op_slot<op_payload>* fd_next = nullptr;
  // Set by ring::cancel, cleared by prep: a cancel was asked for, so a send it cut short
  // reports canceled rather than io_failure (cancellation is a value, decision 0096).
  bool cancel_asked = false;
  // What the kernel reads or writes until the terminal completion: the message header,
  // one iovec, the peer address (`addr` for an IPv4 socket, `addr6` for an IPv6 one; a
  // receive offers the room of both) and its length, and ancillary data.
  ::msghdr msg{};
  ::iovec iov{};
  union {
    ::sockaddr_in addr{};
    ::sockaddr_in6 addr6;
  };
  ::socklen_t addrlen = 0;
  alignas(::cmsghdr) unsigned char control[64]{};
  // Called for every terminal completion before the slot is completed (accounting hooks,
  // used for fire-and-forget transmits). The slot's `flags` hold the CQE's flags by then
  // (a selected buffer's id: IORING_CQE_F_BUFFER).
  void (*on_terminal)(void* ctx, std::int64_t res) noexcept = nullptr;
  void* ctx = nullptr;
  bool cancel_wanted = false; // a cancel found the SQ full; retried by poll() and wait()
  // A linked pair of SQEs (send, then shutdown) under the slot's one key: the first CQE is
  // recorded in link_res and the slot completes with the second. A cancel by key finds
  // whichever is still pending; canceling the send fails the shutdown too.
  std::uint8_t link_cqes = 0; // CQEs still to be recorded before the terminal one
  bool linked = false;        // set by every send submission: finish reads link_res
  // A zero-copy send (IORING_OP_SEND_ZC): its result comes in a first CQE flagged
  // IORING_CQE_F_MORE (kept in link_res), and the slot completes with the notification
  // (IORING_CQE_F_NOTIF), once the kernel no longer reads the buffer.
  bool zero_copy = false;
  std::int64_t link_res = 0; // the first CQE's result of a linked pair or zero-copy send
};

// The io::error for a positive errno value.
io::error from_errno(int e) noexcept;

// Counters a ring keeps, for tests and benchmarks; only the ring writes them.
struct ring_stats {
  std::uint64_t enters = 0;           // io_uring_enter calls, the enter hook's included
  std::uint64_t sqes = 0;             // SQEs prepared
  std::uint64_t cqes = 0;             // CQEs reaped
  std::uint64_t cancels = 0;          // cancel requests submitted
  std::uint64_t submits_deferred = 0; // EAGAIN/EBUSY: SQEs left for the next poll
  std::uint64_t cancels_deferred = 0; // SQ full: cancel requests left for the next poll
  std::uint64_t zero_copy_sends = 0;  // sends submitted as IORING_OP_SEND_ZC
};

// The ring. Its operation slots grow with the load (io::growing_op_table, chunks from the
// page source), as does its table of descriptors' operations; an operation that cannot get
// a slot, an SQE or the memory to track its descriptor fails at once with no_buffer_space
// (decision 0124). Code that uses one takes `ring&`.
class ring {
public:
  using table_type = io::growing_op_table<op_payload>;

  // Slots and descriptor tables from the system pages (alloc::pages).
  ring() noexcept;
  // From `pages` instead (a test's refusing source), which must outlive the ring.
  explicit ring(io::op_page_source pages) noexcept : pages_(pages), table_(pages) {}
  ring(const ring&) = delete;
  ring& operator=(const ring&) = delete;
  ~ring();

  // The CQ's size when init is not given one: twice the operations a ring expects in flight
  // unless told (an operation and its cancel).
  static constexpr unsigned default_operations = 1024;
  // The kernel's largest CQ (IORING_MAX_CQ_ENTRIES).
  static constexpr unsigned max_completions = 65536;

  // Sets up the ring with `entries` submission slots, preferring SINGLE_ISSUER|DEFER_TASKRUN,
  // then COOP_TASKRUN, then none. The completion queue holds twice `operations` (the
  // operations the composition expects in flight at once: its connection limit times the
  // operations a connection holds, plus its listeners and services; an operation and its
  // cancel each complete), rounded up to a power of two, at least twice `entries`, at most
  // max_completions. More than that in flight is not refused: the kernel keeps the excess
  // completions (IORING_FEAT_NODROP, required) until the next enter. Fails with the setup
  // or mmap errno, or with unsupported when the kernel lacks SINGLE_MMAP, EXT_ARG or
  // NODROP or one of the opcodes the operations use. Call once, before any operation.
  io::result<void> init(unsigned entries = 256, unsigned operations = default_operations) noexcept;

  // blocking_event_source. poll() reaps completions without blocking and returns whether it
  // reaped any CQE. It submits what is queued, but for this: the first poll() after a wait()
  // that finds something new leaves it, so that the next wait() submits it in the system call
  // that it sleeps in; a poll() in its place submits it. So with a loop that sleeps here,
  // nothing queued waits for more than one pass, and a ring that is only ever polled (another
  // source sleeps) submits in each poll(). What is left when the loop ends goes when its
  // descriptor is closed or the ring ends. wait() with nothing in flight and no deadline blocks
  // until a signal: nothing else can end it, and returning would make the caller's loop spin.
  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;

  // A zeroed SQE, or nullptr if the submission queue is full even after flushing.
  ::io_uring_sqe* sqe() noexcept;
  // Whether `n` SQEs can be taken now (flushing if needed). After true, the next `n` calls
  // to sqe() succeed without flushing, so a linked chain is published whole.
  [[nodiscard]] bool reserve_sqes(unsigned n) noexcept;
  // Submits queued SQEs now. Never reaps (it runs inside submissions, and reaping resumes
  // coroutines). If the kernel is out of resources or its CQ overflowed (EAGAIN, EBUSY),
  // the rest is submitted by the next poll() or wait(); any other error panics.
  void flush() noexcept;
  // Asks the kernel to cancel the operation in `s` (its completion arrives later). With
  // the SQ full, the request is kept and sent by the next poll() or wait().
  void cancel(table_type::slot& s) noexcept;
  // Cancels every operation on `fd`, each by its own key, and closes `fd`: now when none is
  // live, else at the terminal completion of the last of them. The kernel resolves some
  // operations' descriptors by number only when it issues them (an SQE not yet submitted, a
  // linked IORING_OP_SHUTDOWN after its send, run by an io-wq worker), so the number stays
  // taken until nothing can still name it: a socket opened meanwhile never gets it. The
  // caller gives up `fd` at the call. Walks only `fd`'s own operations (its list, which
  // prep links each into and the terminal completion takes it off).
  void close_fd(int fd) noexcept;

  // For prep: puts `op` on `fd`'s list of operations in the kernel (a second call for the
  // same slot, a linked pair's, does nothing). False when the descriptor table could not
  // grow to `fd` (no memory): the operation fails with no_buffer_space.
  [[nodiscard]] bool track(table_type::slot& op, int fd) noexcept;
  // For prep, when the SQE it tracked `op` for could not be had: takes `op` off its list.
  void untrack(table_type::slot& op) noexcept;
  // For a stream's receive that the kernel ended with 0 bytes: how the connection of `fd` was
  // lost, or no error when its peer ended its output. The kernel tells a reset or a time-out to
  // one operation only, which may have been a write, and calls it an end afterwards. A peer
  // that ended its output and then timed out a write is called lost too.
  [[nodiscard]] io::error lost(int fd) const noexcept {
    return static_cast<std::uint32_t>(fd) < fds_size_ ? fds_[fd].lost : io::error{};
  }

  // Test seam: when set, `hook` runs in place of each io_uring_enter call and returns its
  // result (a count or -errno), or `enter_passthrough` to make the real call.
  static constexpr int enter_passthrough = -0x7fffffff;
  using enter_hook = int (*)(void* ctx, unsigned to_submit, unsigned flags) noexcept;
  void set_enter_hook(enter_hook hook, void* ctx) noexcept {
    hook_ = hook;
    hook_ctx_ = ctx;
  }

  // io_uring_register(2) with `opcode` on the ring: 0, or the negated errno. For the
  // backend's own registered resources (buffer_ring), after init.
  int register_resource(unsigned opcode, void* arg, unsigned count) noexcept;

  table_type& table() noexcept { return table_; }
  // The ring's page source (its constructor's): for state a backend operation keeps beside
  // its slot (multishot accept's queue).
  [[nodiscard]] io::op_page_source pages() const noexcept { return pages_; }
  // Fired each time the ring closes a descriptor (close_fd's own, at once or after the last
  // operation on it ended): a wait for a free descriptor number wakes then, not at the
  // connection's end, which comes first when operations were still in the kernel
  // (io::accept_loop). A registration runs once; register again after it fired.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept { return freed_.token(); }
  // The submission queue's size (after init): the SQEs that can be prepared before a flush.
  [[nodiscard]] unsigned sq_entries() const noexcept { return sq_entries_; }
  // The IORING_SETUP_* flags the kernel accepted, and its IORING_FEAT_* features (after init).
  [[nodiscard]] std::uint32_t setup_flags() const noexcept { return setup_flags_; }
  [[nodiscard]] std::uint32_t features() const noexcept { return features_; }
  // Whether the kernel's opcode probe listed IORING_OP_`op`.
  [[nodiscard]] bool op_supported(unsigned op) const noexcept {
    return op < 256 && (ops_[op / 64] >> (op % 64)) & 1;
  }
  [[nodiscard]] const ring_stats& stats() const noexcept { return stats_; }
  // For the send operations only: count a send submitted as IORING_OP_SEND_ZC.
  void count_zero_copy() noexcept { ++stats_.zero_copy_sends; }

  // The user_data of the ring's own cancel requests; no slot's op_id packs to it (a slot
  // index is below the growing table's limit, never all ones).
  static constexpr std::uint64_t internal_tag = ~std::uint64_t{0};

private:
  // A descriptor's operations in the kernel (a list through their payloads), whether close_fd
  // asked for it to be closed when the last of them ends, and lost()'s answer, until the close.
  struct fd_ops {
    table_type::slot* head = nullptr;
    bool close_pending = false;
    io::error lost{};
  };
  // Keeps for lost() what ended the connection of the descriptor of `s`, when `res` says so.
  [[gnu::cold, gnu::noinline]] void note_lost(const table_type::slot& s, std::int32_t res) noexcept;

  bool reap() noexcept;
  int enter(unsigned to_submit, unsigned min_complete, unsigned flags, void* arg,
            std::size_t argsz) noexcept;
  // What a call that submits returned: takes the operations that the kernel has off
  // unsubmitted_. False when it has no room for the rest now.
  bool taken(int r) noexcept;
  // Whether completions wait that the kernel posts only when the thread enters.
  [[nodiscard]] bool completions_wait() const noexcept;
  // wait()'s system call, with what is not submitted yet.
  void sleep(time::instant deadline) noexcept;
  void retry_cancels() noexcept;
  bool submit_cancel(table_type::slot& s) noexcept;
  // At `s`'s terminal completion: takes it off its descriptor's list, and closes the
  // descriptor when close_fd asked and `s` was the last.
  void end_on_fd(table_type::slot& s) noexcept;
  // Grows fds_ to hold `fd` (doubling). False when the page source refuses.
  bool grow_fds(int fd) noexcept;
  // Closes `fd` (the ring's close of close_fd) and fires descriptor_freed().
  void close_now(int fd) noexcept;

  // The ring descriptor and the kernel-shared maps, set by init and released by the
  // destructor; the sq_/cq_ pointers point into the maps.
  int fd_ = -1;
  void* sq_map_ = nullptr;
  std::size_t sq_map_size_ = 0;
  void* cq_map_ = nullptr;
  std::size_t cq_map_size_ = 0;
  ::io_uring_sqe* sqes_ = nullptr;
  std::size_t sqes_size_ = 0;
  unsigned* sq_head_ = nullptr;
  unsigned* sq_tail_ = nullptr;
  unsigned* sq_mask_ = nullptr;
  unsigned* sq_array_ = nullptr;
  unsigned* sq_flags_ = nullptr; // IORING_SQ_TASKRUN, IORING_SQ_CQ_OVERFLOW: set by the kernel
  unsigned sq_entries_ = 0;
  unsigned* cq_head_ = nullptr;
  unsigned* cq_tail_ = nullptr;
  unsigned* cq_mask_ = nullptr;
  ::io_uring_cqe* cqes_ = nullptr;
  unsigned local_tail_ = 0;       // SQEs prepared but not yet published
  unsigned unsubmitted_ = 0;      // SQEs published but not yet accepted by io_uring_enter
  unsigned pending_internal_ = 0; // in-flight cancel requests
  bool cancels_deferred_ = false; // some slot has cancel_wanted
  // The next poll() may leave what is not submitted for the sleep after it: set by wait(),
  // and used up by the poll that does.
  bool may_leave_ = false;
  enter_hook hook_ = nullptr; // the test seam (set_enter_hook)
  void* hook_ctx_ = nullptr;
  std::uint32_t setup_flags_ = 0;
  std::uint32_t features_ = 0;
  std::uint64_t ops_[4]{}; // supported opcodes, one bit each, from init's probe
  io::op_page_source pages_;
  fd_ops* fds_ = nullptr; // indexed by descriptor number, fds_size_ entries, from pages_
  std::uint32_t fds_size_ = 0;
  table_type table_;
  ring_stats stats_{};
  io::cancel_source freed_; // descriptor_freed()'s; fired and reset by close_now, never left set
};

static_assert(io::blocking_event_source<ring>);

// Common pieces of the operation policies (slot_awaiter Ops).
struct ops_base {
  using backend_type = ring;
  using table_type = ring::table_type;
  static table_type& table(ring& r) noexcept { return r.table(); }
  static void cancel(ring& r, table_type::slot& s) noexcept { r.cancel(s); }
  // An SQE for opcode `op` on `fd`, its user_data the slot's packed op_id, the slot on
  // `fd`'s list (ring::track); no_buffer_space when the submission queue is full or the
  // descriptor table cannot grow.
  static io::result<::io_uring_sqe*> prep(ring& r, table_type::slot& s, unsigned op,
                                          int fd) noexcept {
    const bool tracked = s.payload.on_fd;
    if (!r.track(s, fd))
      return std::unexpected(io::error::no_buffer_space);
    ::io_uring_sqe* e = r.sqe();
    if (!e) {
      if (!tracked)
        r.untrack(s);
      return std::unexpected(io::error::no_buffer_space);
    }
    e->opcode = static_cast<std::uint8_t>(op);
    e->fd = fd;
    e->user_data = r.table().id_of(s).pack();
    s.payload.fd = fd;
    s.payload.fd_closed = false;
    s.payload.cancel_asked = false;
    return e;
  }
};

// Transfer into the lease's spare region (read/recv) or from its active region (write/send).
struct transfer_ops : ops_base {
  using params_type = int; // fd
  using result_type = io::completion<std::size_t>;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&& l) noexcept {
    return {std::unexpected(e), std::move(l)};
  }
};
// IORING_OP_RECV into the lease's spare region; invalid_argument when it has none (the
// kernel would complete with 0, which reads as end of stream). An end that hides a lost
// connection (ring::lost) is that failure.
struct recv_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
  static result_type finish(ring& owner, table_type::slot& slot) noexcept;
};
// Stream sends with a write mode. io::flush is ring::flush() once the send is queued: what the ring
// holds is submitted before the call returns. io::more and io::write leave that to poll()
// and wait().
// io::end sends the whole region (MSG_WAITALL) with IORING_OP_SHUTDOWN linked after it
// (IOSQE_IO_LINK): a send that fails or comes up short cancels the shutdown, and the completion
// reports the first failure.
struct send_params {
  int fd;
  io::write_mode o;
  bool shut;              // the stream's writes are shut down: fail with closed
  bool zero_copy = false; // owned whole-region sends as IORING_OP_SEND_ZC where available
  // With io::end: set to true once the send and shutdown are submitted (a
  // failure before that leaves the stream writable). The stream outlives the submission.
  bool* shut_on_submit = nullptr;
};
struct send_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(ring& r, table_type::slot& s, const send_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};
// The whole active region (MSG_WAITALL); on success the lease is released and the result
// carries an empty one (io::owned_write_stream). A short send is an error, lease returned.
struct send_all_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(ring& r, table_type::slot& s, const send_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};
// IORING_OP_READ into the lease's spare region (the TAP device, the doorbell's eventfd).
struct read_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
};
// io::gather_write_stream: one IORING_OP_SENDMSG over the lease's gather table (its iovecs
// in the table's scratch, the msghdr in the slot, both alive until the terminal
// completion). A partial send is a partial write; one with io::end sends it all
// (MSG_WAITALL) and links the shutdown, as send_ops does.
struct gather_send_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(ring& r, table_type::slot& s, const send_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};

} // namespace vtr::uring
