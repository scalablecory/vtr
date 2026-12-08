// Native io_uring backend (decision 0017): raw syscalls and mmapped rings, no liburing.
//
// A ring is an io::blocking_event_source: poll() submits queued SQEs and reaps CQEs,
// wait(deadline) blocks in io_uring_enter until a completion or the deadline. Every
// operation lives in the ring's op_table (see vtr/io/op_table.hpp); CQE user_data is the
// packed op_id, so completions for abandoned or reused slots are recognised. The ring is
// single-issuer: use it from one thread. It does not depend on the executor; any loop that
// calls poll()/wait() can drive it.
#pragma once

#include <cstdint>
#include <linux/io_uring.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <vtr/io/concepts.hpp>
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
  int fd = -1;
  ::msghdr msg{};
  ::iovec iov{};
  ::sockaddr_in addr{};
  ::socklen_t addrlen = 0;
  alignas(::cmsghdr) unsigned char control[64]{};
  // Called for every terminal completion before the slot is completed (accounting hooks,
  // used for fire-and-forget transmits).
  void (*on_terminal)(void* ctx, std::int64_t res) noexcept = nullptr;
  void* ctx = nullptr;
};

io::error from_errno(int e) noexcept;

struct ring_stats {
  std::uint64_t enters = 0;
  std::uint64_t sqes = 0;
  std::uint64_t cqes = 0;
  std::uint64_t cancels = 0;
};

class ring {
public:
  static constexpr std::size_t max_ops = 1024;
  using table_type = io::op_table<op_payload, max_ops>;

  ring() noexcept = default;
  ring(const ring&) = delete;
  ring& operator=(const ring&) = delete;
  ~ring();

  // Sets up the ring, preferring SINGLE_ISSUER|DEFER_TASKRUN, then COOP_TASKRUN, then none.
  io::result<void> init(unsigned entries = 256) noexcept;

  // blocking_event_source
  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;

  // A zeroed SQE, or nullptr if the submission queue is full even after flushing.
  ::io_uring_sqe* sqe() noexcept;
  // Submits queued SQEs now.
  void flush() noexcept;
  // Asks the kernel to cancel the operation in `s` (its completion arrives later).
  void cancel(table_type::slot& s) noexcept;
  // Cancels every operation on `fd`.
  void cancel_fd(int fd) noexcept;

  table_type& table() noexcept { return table_; }
  [[nodiscard]] std::uint32_t setup_flags() const noexcept { return setup_flags_; }
  [[nodiscard]] std::uint32_t features() const noexcept { return features_; }
  [[nodiscard]] bool op_supported(unsigned op) const noexcept {
    return op < 256 && (ops_[op / 64] >> (op % 64)) & 1;
  }
  [[nodiscard]] const ring_stats& stats() const noexcept { return stats_; }

  static constexpr std::uint64_t internal_tag = ~std::uint64_t{0};

private:
  bool reap() noexcept;
  int enter(unsigned to_submit, unsigned min_complete, unsigned flags, void* arg,
            std::size_t argsz) noexcept;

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
  unsigned sq_entries_ = 0;
  unsigned* cq_head_ = nullptr;
  unsigned* cq_tail_ = nullptr;
  unsigned* cq_mask_ = nullptr;
  ::io_uring_cqe* cqes_ = nullptr;
  unsigned local_tail_ = 0; // SQEs prepared but not yet published
  unsigned unsubmitted_ = 0;
  unsigned pending_internal_ = 0; // in-flight cancel requests
  std::uint32_t setup_flags_ = 0;
  std::uint32_t features_ = 0;
  std::uint64_t ops_[4]{};
  table_type table_;
  ring_stats stats_{};
};

static_assert(io::blocking_event_source<ring>);

// Common pieces of the operation policies (slot_awaiter Ops).
struct ops_base {
  using backend_type = ring;
  using table_type = ring::table_type;
  static table_type& table(ring& r) noexcept { return r.table(); }
  static void cancel(ring& r, table_type::slot& s) noexcept { r.cancel(s); }
  static io::result<::io_uring_sqe*> prep(ring& r, table_type::slot& s, unsigned op,
                                          int fd) noexcept {
    ::io_uring_sqe* e = r.sqe();
    if (!e)
      return std::unexpected(io::error::no_buffer_space);
    e->opcode = static_cast<std::uint8_t>(op);
    e->fd = fd;
    e->user_data = r.table().id_of(s).pack();
    s.payload.fd = fd;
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
struct recv_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
};
struct send_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
};
// The whole active region (MSG_WAITALL); on success the lease is released and the result
// carries an empty one (io::owned_write_stream). A short send is an error, lease returned.
struct send_all_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};
struct read_ops : transfer_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
};

} // namespace vtr::uring
