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
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::uring {

// CLOCK_MONOTONIC as a vtr::time::clock. Ring deadlines are on this clock.
struct monotonic_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<monotonic_clock>);

// Per-operation kernel-visible state, kept in the slot so it outlives abandoned callers.
struct op_payload {
  int fd = -1; // the descriptor the operation was submitted on (close_fd matches it)
  // Set by close_fd, cleared by prep: the operation was canceled because its descriptor
  // is being closed, so a policy may report closed rather than canceled.
  bool fd_closed = false;
  // Set by close_fd, cleared at the terminal completion (and by prep): `fd` is closed then,
  // once no other live operation still holds it (close_fd).
  bool close_after = false;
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

// Constructed as a sized_ring<max_ops>, which holds the operation slots; code that uses
// one takes `ring&`.
class ring {
public:
  using table_type = io::op_table<op_payload>;

protected:
  explicit ring(std::span<table_type::slot> ops) noexcept : table_(ops) {}

public:
  ring(const ring&) = delete;
  ring& operator=(const ring&) = delete;
  ~ring();

  // Sets up the ring with `entries` submission slots, preferring SINGLE_ISSUER|DEFER_TASKRUN,
  // then COOP_TASKRUN, then none. Fails with the setup or mmap errno, or with unsupported
  // when the kernel lacks SINGLE_MMAP, EXT_ARG or NODROP or one of the opcodes the
  // operations use. Call once, before any operation.
  io::result<void> init(unsigned entries = 256) noexcept;

  // blocking_event_source. poll() submits what is queued and reaps completions without
  // blocking; it returns whether it reaped any CQE. wait() with nothing in flight and
  // no deadline blocks until a signal: nothing else can end it, and returning would make
  // the caller's loop spin.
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
  // caller gives up `fd` at the call.
  void close_fd(int fd) noexcept;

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
  // index is below sized_ring's limit, never all ones).
  static constexpr std::uint64_t internal_tag = ~std::uint64_t{0};

private:
  bool reap() noexcept;
  int enter(unsigned to_submit, unsigned min_complete, unsigned flags, void* arg,
            std::size_t argsz) noexcept;
  void retry_cancels() noexcept;
  bool submit_cancel(table_type::slot& s) noexcept;
  // At `s`'s terminal completion, for close_fd: closes its descriptor unless another
  // operation close_fd marked still holds it.
  void close_after_terminal(table_type::slot& s) noexcept;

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
  enter_hook hook_ = nullptr;     // the test seam (set_enter_hook)
  void* hook_ctx_ = nullptr;
  std::uint32_t setup_flags_ = 0;
  std::uint32_t features_ = 0;
  std::uint64_t ops_[4]{}; // supported opcodes, one bit each, from init's probe
  table_type table_;
  ring_stats stats_{};
};

static_assert(io::blocking_event_source<ring>);

namespace detail {
template <std::size_t N>
struct ring_slots {
  std::array<ring::table_type::slot, N> slots{};
};
} // namespace detail

// A ring with room for `MaxOps` operations in flight (the completion queue is sized to
// twice that: an operation and its cancel. A linked send and shutdown, and a zero-copy
// send (its completion and its notification), have two CQEs, so a ring full of them, all
// canceled, can exceed it; the kernel then keeps the excess
// (IORING_FEAT_NODROP, required) and the next enter posts it). A submission past MaxOps
// fails with no_buffer_space.
template <std::size_t MaxOps = 1024>
class sized_ring : private detail::ring_slots<MaxOps>, public ring {
  static_assert(MaxOps > 0 && MaxOps <= 32768); // the kernel caps the CQ at 65536 entries
public:
  static constexpr std::size_t max_ops = MaxOps;
  sized_ring() noexcept : ring(this->slots) {}
};

// Common pieces of the operation policies (slot_awaiter Ops).
struct ops_base {
  using backend_type = ring;
  using table_type = ring::table_type;
  static table_type& table(ring& r) noexcept { return r.table(); }
  static void cancel(ring& r, table_type::slot& s) noexcept { r.cancel(s); }
  // An SQE for opcode `op` on `fd`, its user_data the slot's packed op_id; no_buffer_space
  // when the submission queue is full.
  static io::result<::io_uring_sqe*> prep(ring& r, table_type::slot& s, unsigned op,
                                          int fd) noexcept {
    ::io_uring_sqe* e = r.sqe();
    if (!e)
      return std::unexpected(io::error::no_buffer_space);
    e->opcode = static_cast<std::uint8_t>(op);
    e->fd = fd;
    e->user_data = r.table().id_of(s).pack();
    s.payload.fd = fd;
    s.payload.fd_closed = false;
    s.payload.close_after = false; // never left set: a reused slot must not close its fd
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
// kernel would complete with 0, which reads as end of stream).
struct recv_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
};
// Stream sends with a write option (decision 0027). Kernel sockets do not buffer on our
// side, so flush is none. flush_and_shutdown_write sends the whole region (MSG_WAITALL)
// with IORING_OP_SHUTDOWN linked after it (IOSQE_IO_LINK): a send that fails or comes up
// short cancels the shutdown, and the completion reports the first failure.
struct send_params {
  int fd;
  io::write_option o;
  bool shut;              // the stream's writes are shut down: fail with closed
  bool zero_copy = false; // owned whole-region sends as IORING_OP_SEND_ZC where available
  // flush_and_shutdown_write: set to true once the send and shutdown are submitted (a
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
// completion). A partial send is a partial write; flush_and_shutdown_write sends it all
// (MSG_WAITALL) and links the shutdown, as send_ops does.
struct gather_send_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(ring& r, table_type::slot& s, const send_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};

} // namespace vtr::uring
