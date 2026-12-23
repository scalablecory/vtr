// A Windows I/O ring under the async-io concepts (decision 0212): files, beside the sockets
// of the completion port it is attached to.
//
// A ring has no loop of its own: the port's poll() and wait() submit what was queued since
// the last pass, all at once, and deliver what has completed. A ring belongs to the port's
// thread. Every operation lives in the ring's op_table (vtr/io/growing_op_table.hpp): its
// slot holds the lease until the terminal completion, whatever became of the coroutine that
// started it.
//
// Lifetime: Windows goes on writing into the buffers of a ring that is closed (CloseIoRing
// returns at once), so ~ring cancels its operations and collects every one of them before it
// closes. The port outlives the ring, and the ring its files. A ring is not destroyed from
// a coroutine that the port is resuming.
//
// Flushing: a ring's own flush holds the thread that submits it until the disk is done, so
// flushes run on a thread of Windows' pool instead (block.hpp). That thread touches one
// slot's payload and hands it back; nothing of the program runs there.
//
// Limits: operations wait in the ring's completion queue, whose size is fixed when the ring
// is made. Each holds two places there, its own and one for the request that cancels it, so
// a full ring can still be ended. An operation beyond that fails at once with
// no_buffer_space (decision 0124).
//
// No Windows header is included here.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vtr/io/growing_op_table.hpp>
#include <vtr/iocp/port.hpp>

namespace vtr::ioring {

class ring;
class file_handle;
struct op_payload;
using op_slot = io::growing_op_slot<op_payload>;

// Per-operation state, kept in the slot so it outlives abandoned callers.
struct op_payload {
  ring* on = nullptr;
  // The file: its handle, its owner (null once it is closed) and its other operations. A
  // file closed with operations under way leaves the handle to the last of them.
  void* file = nullptr;
  file_handle* owner = nullptr;
  op_slot* file_next = nullptr;
  op_slot* file_prev = nullptr;
  bool cancelable = false;      // the ring has it, and no cancel was asked for yet
  bool flush_after = false;     // a write to be flushed before it completes
  std::uint32_t wanted = 0;     // the bytes a transfer asked for
  std::uint32_t flush_code = 0; // what a flush ended with, a Windows error code
  op_slot* flushed_next = nullptr;
};

// How a ring is made.
struct ring_options {
  // Transfers that may be under way at once, 1 to 65536, and what one submission carries.
  // Windows rounds it up (to 8 at least); ring::entries() says to what.
  std::uint32_t entries = 256;
  // The interface version to ask Windows for; 0: the newest this Windows has.
  std::uint32_t version = 0;
};

// Counters a ring keeps, for tests and benchmarks; only the ring writes them.
struct ring_stats {
  std::uint64_t submissions = 0; // SubmitIoRing calls
  std::uint64_t completions = 0; // completions taken, cancel requests' included
  std::uint64_t cancels = 0;     // cancel requests given to Windows
  std::uint64_t flushes = 0;     // flushes given to the thread pool
  std::uint64_t packets = 0;     // packets asked of the port before it slept
};

// The ring. Its files are block_file (block.hpp).
class ring {
public:
  using table_type = io::growing_op_table<op_payload>;

  // Throws: invalid_argument (invalid_argument) for `entries` out of its range;
  // invalid_argument (unsupported) when this Windows has no I/O rings, not the version
  // asked for, or none that writes files (interface versions 1 and 2); io_failure when
  // Windows refuses the ring otherwise.
  explicit ring(iocp::port& port, const ring_options& options = {});
  ring(const ring&) = delete;
  ring& operator=(const ring&) = delete;
  // Cancels what is under way and blocks until all of it has ended.
  ~ring();

  [[nodiscard]] iocp::port& port() const noexcept { return port_; }
  table_type& table() noexcept { return table_; }
  // The transfers that may be under way at once.
  [[nodiscard]] std::uint32_t entries() const noexcept { return entries_; }
  // What has not ended yet: transfers, cancel requests and flushes.
  [[nodiscard]] std::size_t in_flight() const noexcept { return expected_ + flushing_; }
  [[nodiscard]] const ring_stats& stats() const noexcept { return stats_; }

  // For the operations of a file (src/block.cpp). queue_*: gives Windows the operation in
  // `slot` at the next pass; false when the queues are full.
  [[nodiscard]] bool queue_read(op_slot& slot, std::byte* to, std::uint64_t offset) noexcept;
  [[nodiscard]] bool queue_write(op_slot& slot, const std::byte* from, std::uint64_t offset,
                                 bool through) noexcept;
  // Gives the slot's file to the thread pool to flush; false when Windows refuses the work.
  [[nodiscard]] bool start_flush(op_slot& slot) noexcept;
  // Asks Windows to end the operation early; its completion arrives later either way.
  void cancel(op_slot& slot) noexcept;

private:
  // The port's hook: packet_source's functions get it back as the ring.
  struct source : iocp::packet_source {
    ring* self = nullptr;
  };
  // The pool's thread hands a flushed slot back.
  static void flushed(op_slot& slot, std::uint32_t code) noexcept;
  friend struct flush_work;

  bool pass(bool blocking) noexcept;
  // Room for one more transfer, and for the entry that says so.
  bool admit() noexcept;
  // Room for one more entry, submitting what is queued if that makes it.
  bool make_room() noexcept;
  bool queued(op_slot& slot, bool built) noexcept;
  // Gives Windows the queued entries; false when it is short of memory: try again later.
  bool submit() noexcept;
  // Delivers what has completed. True when there was something.
  bool collect() noexcept;
  void deliver(op_slot& slot, std::int64_t result) noexcept;
  void wait_for_packet() noexcept;
  void open(const ring_options& options);
  void close() noexcept;

  iocp::port& port_;
  source source_{};
  // Handles, null until opened: the ring, the event Windows sets when completions arrive,
  // and the object that turns the event into a packet on the port.
  void* ring_ = nullptr;
  void* event_ = nullptr;
  void* packet_ = nullptr;
  std::uint32_t entries_ = 0;
  std::uint32_t completions_ = 0; // the completion queue's size
  std::uint32_t queued_ = 0;      // entries built and not submitted
  std::size_t expected_ = 0;      // completions still to come from the ring
  std::size_t cancelable_ = 0;    // transfers that hold a place for a cancel's completion
  std::size_t flushing_ = 0;      // operations with the thread pool, not yet delivered
  bool packet_asked_ = false;     // packet_ is waiting for the event
  table_type table_;
  ring_stats stats_{};
  // Written by the pool's threads too: slots flushed, and callbacks not yet done with this
  // object.
  std::atomic<op_slot*> flushed_{nullptr};
  std::atomic<std::size_t> callbacks_{0};
};

} // namespace vtr::ioring
