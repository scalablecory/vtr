// StorVSC: Hyper-V's synthetic SCSI controller on one VMBus channel (`storvsc`), and each disk
// behind it as an io::block_device (`storvsc_disk`). Decision 0203 has the design, the sources,
// and where the driver differs from other guests.
//
// One core: the channel's. Its event loop polls the bus, the interrupts, then the controller,
// whose poll() alone reads the channel and resumes what waits for a disk.
//
// Nothing is copied: the host reads and writes the caller's lease where it is, so the lease is
// the controller's until the host completes the request or has closed the channel.
//
// What may be believed about a write:
//  - It is done when the host says so, for all its bytes, and in every place that can say it.
//    Completed short, or with success here and an error there, it failed.
//  - A write that failed may have reached the disk in whole, in part or not at all, and so may
//    one that timed out, or that was in flight when the disk or the controller went away.
//    Writing the same blocks again is right; until then they may hold anything of the two.
//  - The driver sends a command again itself only where the host said that it was not carried
//    out (a unit attention).
//  - The host may still carry out a write it has not completed. So when a request times out the
//    whole controller fails, and only stop(), which closes the channel, makes way for others:
//    an old write cannot land on top of a new one.
//  - flush() always goes to the host. After one that failed, what it was to make durable may
//    be lost, and a later flush does not cover it: write those blocks again.
//  - Writes completed and not yet flushed are taken for lost when the driver can no longer know
//    that this is the same disk with the same cache: it was reset, it is gone or may be another,
//    or the controller was stopped, in good order or not. The next flush() fails for them, once.
//    A forced write does not tell of them: it fails only if it may be lost itself.
//  - The driver cannot say whether a disk it opens again is the one it had, only that the host
//    said nothing of it. What was flushed is on the disk that was there then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/storvsc_error.hpp>
#include <vtr/hyperv/storvsc_message.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

class storvsc_disk;
class guest; // guest.hpp has both
struct device_place;

// Requests one controller can have in flight, all its disks together.
inline constexpr std::size_t storvsc_requests = 64;
// The most one request moves; the host may take less.
inline constexpr std::uint32_t storvsc_transfer_max = 256u << 10;

// How to start the controller.
struct storvsc_config {
  std::uint32_t vp;                                    // this core: vp_index()
  std::size_t out_ring_bytes;                          // as open_options has it
  time::duration reply_timeout = time::seconds(10);    // each answer while it starts
  time::duration request_timeout = time::seconds(180); // of a request; up to a quarter more
  time::duration drain_timeout = time::seconds(30);    // stop(): requests still in flight
  // start() panics on what this refuses.
  [[nodiscard]] bool valid() const noexcept {
    return reply_timeout.ns > 0 && request_timeout.ns >= 4 && drain_timeout.ns > 0;
  }
};

// The same for a controller that takes its memory from its machine.
struct storvsc_options {
  std::size_t ring_pages = 16; // of each of its two rings
  time::duration request_timeout = time::seconds(180);
  // start() panics on what this refuses: less than two pages, and more than the bus can share.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_pages >= 2 && ring_pages <= gpadl_pages_max / 2 && request_timeout.ns >= 4;
  }
};

// Counters, of all the disks together.
struct storvsc_stats {
  std::uint64_t reads = 0, writes = 0, flushes = 0; // that ended well
  std::uint64_t failed = 0;                         // reads, writes and flushes that did not
  std::uint64_t repeated = 0;                       // commands sent again
  std::uint64_t short_transfers = 0; // success, for another number of bytes than asked
  std::uint64_t contradictory = 0;   // success from the adapter and the disk, not from the host
  std::uint64_t unexpected = 0;      // packets that answer nothing, or make no sense
};

// One controller. Not moved: the bus and the interrupts hold its channel's address.
class storvsc {
public:
  // All outlive the object.
  storvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts) noexcept;
  // The same three of a machine's: make the machine first, so that it is destroyed last.
  explicit storvsc(guest& vm) noexcept;
  // No coroutine waits on the controller or its disks. Without a stop() before, the leases of
  // requests the host has not completed are dropped, never released.
  ~storvsc();
  storvsc(const storvsc&) = delete;
  storvsc& operator=(const storvsc&) = delete;

  // Opens the controller behind `offer`, with `rings` as vmbus::open takes them. False if
  // canceled. After anything but true, stop() returns the rings, unless the channel could not
  // even be opened: the bus has them then.
  // Throws: what vmbus::open throws; `io_failure`: `host_timeout`, what broke the channel, or
  // storvsc_error's `no_version` and `refused`; `protocol_failure` (`bad_reply`);
  // `state_conflict` (`channel_in_use`) unless the controller is new or was stopped.
  task<bool> start(channel_offer offer, lease rings, storvsc_config config,
                   io::cancel_token token = {});
  // The same with memory of the machine's: `co_await controller.start(vm.first(scsi_class))`. The
  // guest's run() stops the controller, which gives the memory back.
  // Throws: as above, but for a silent host `io_failure` (`guest_error::controller_silent`); the
  // same kind (`no_controller`) where the machine has none; `out_of_space` without memory.
  task<void> start(device_place place, storvsc_options options = {});

  // Ends the controller, whatever state it is in, and returns the rings' memory (empty if it
  // was not started). From the call on, requests are refused as `closed`; those in flight have
  // drain_timeout to end, and the rest fail. It flushes nothing: that is the caller's to do
  // first, and what was not flushed fails the next life's first flush. The controller can be
  // started again, and its disks opened again. A host that has withdrawn the channel and does
  // not say that it let go of it keeps the memory: the rings are empty then, and the leases of
  // requests in flight are dropped, never released.
  // Throws: `io_failure` (`host_timeout`): the host did not let go of a channel it still
  // offers. The controller cannot be used again until it has, and another stop() then gives back
  // the rest: once no memory is withheld (vmbus::withheld_pages), as after vmbus::disconnect.
  // `out_of_space` without memory for its frame: then nothing has begun.
  task<lease> stop();

  // The logical units of `target`, written to `out` as far as they fit; returns how many there
  // are, 0 if there is no such target. They need not be disks. `scratch` is 4-aligned, with
  // room for 8 bytes and 8 for each expected. Empty if canceled.
  // Throws: as storvsc_disk::open.
  task<std::optional<std::size_t>> find_disks(std::uint8_t target, std::span<std::uint8_t> out,
                                              lease scratch, io::cancel_token token = {});

  // For the event loop, after the bus and the interrupts.
  bool poll() noexcept;

  // Whether requests are taken.
  [[nodiscard]] bool running() const noexcept { return stage_ == stage::running && !failed_; }
  // Whether it failed because the host left a request without an answer.
  [[nodiscard]] bool host_silent() const noexcept { return failed_ == io::error::timed_out; }
  [[nodiscard]] storage_version version() const noexcept { return version_; }
  // The most one request may move, as the host said.
  [[nodiscard]] std::uint32_t max_transfer_bytes() const noexcept { return max_transfer_; }
  // Requests whose lease the controller has.
  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }
  // How often the host said that disks came or went. find_disks() says which.
  [[nodiscard]] std::uint64_t bus_changes() const noexcept { return bus_changes_; }
  [[nodiscard]] const storvsc_stats& stats() const noexcept { return stats_; }

private:
  friend class storvsc_disk;

  // closing: stop() no longer reads the channel. lost: it failed.
  enum class stage : std::uint8_t { idle, starting, running, stopping, closing, lost };
  enum class sent : std::uint8_t { yes, full, failed };
  enum class kind : std::uint8_t { read, write, flush, question };
  // A request, beside its lease and its waiter.
  struct request {
    scsi_command command;
    storvsc_disk* disk = nullptr; // null once it is destroyed, and for find_disks()
    std::uint64_t covers = 0;     // a flush's: the disk's writes_ when it was asked for
    std::uint32_t reported = 0;   // and how many of its losses_ are not this one's to tell
    std::uint32_t doubts = 0;     // the disk's when it was sent
    std::uint32_t bytes = 0;      // of the caller's data
    std::uint32_t tick = 0;       // when it was asked for
    scsi_address address;
    kind what = kind::question;
    std::uint8_t repeats = 0;
    bool forced = false;      // a write that no cache keeps
    bool flush_after = false; // a write that is to be followed by a flush
    bool due = false;         // to be sent when the ring has room: the host does not have it
  };
  using table_type = io::op_table<request, storvsc_requests>;
  using slot = table_type::slot;
  // A request's lease, for its caller; empty while the host may still have the memory.
  static lease buffer_of(slot& which) noexcept {
    return which.retained ? lease{} : std::move(which.buffer);
  }
  // How a question ended, beside its lease.
  struct answer {
    scsi_verdict verdict = scsi_verdict::failed;
    std::uint32_t bytes = 0;
    std::optional<io::error> error = {}; // no answer: canceled, or the controller's failure
    lease buffer = {};
  };
  // The policies of io::slot_awaiter, for transfers, flushes and questions.
  struct transfer_params {
    std::uint64_t lba;
    std::uint32_t count;
    kind what;
    io::block_write option;
  };
  struct question_params {
    scsi_command command;
    storvsc_disk* disk;
    scsi_address address;
  };
  struct transfer_ops;
  struct flush_ops;
  struct question_ops;
  struct tick_timer : exec::timer {
    storvsc* owner = nullptr;
  };

  // storvsc.cpp: starting, stopping, and questions about disks.
  task<std::optional<storage_reply>> step(storage_operation operation, std::uint16_t word,
                                          io::cancel_token token);
  task<answer> ask(scsi_command command, storvsc_disk* disk, scsi_address address, lease buffer,
                   io::cancel_token token);
  bool any_pending() noexcept;

  // storvsc_data.cpp: the channel.
  std::uint64_t step_transaction() const noexcept;
  std::uint32_t depth() const noexcept;
  sent send(const outgoing_packet& packet) noexcept;
  sent dispatch(slot& which) noexcept;
  io::result<bool> submit(slot& which) noexcept;
  std::optional<io::error> refusal() noexcept;
  bool serve(const bool& destroyed) noexcept;
  bool resend() noexcept;
  bool fail_requests(const bool& destroyed) noexcept;
  void on_packet(const incoming_packet& packet) noexcept;
  void on_completion(const incoming_packet& packet) noexcept;
  void on_result(slot& which, const incoming_packet& packet) noexcept;
  void on_done(slot& which, std::uint32_t transferred) noexcept;
  static void ask_flush(request& what, const storvsc_disk& disk) noexcept;
  void finish(slot& which, std::int64_t result, scsi_verdict verdict) noexcept;
  void fail(io::error why) noexcept;
  void break_channel(error why) noexcept;
  void tick() noexcept;

  exec::executor* ex_;
  vmbus* bus_;
  vmbus_interrupts* interrupts_;
  vmbus_channel channel_;
  detail::condition_list waits_; // start() and stop()
  table_type table_;
  tick_timer timer_; // armed while there are requests
  storvsc_config config_{};
  storvsc_stats stats_;

  stage stage_ = stage::idle;
  storage_version version_{};
  std::uint32_t offer_ = 0; // the serial of the one it was started on
  std::uint32_t max_transfer_ = 0;
  std::uint32_t session_ = 0; // counts the starts: a disk is opened in one
  std::uint32_t tick_ = 0;    // quarters of request_timeout
  std::uint64_t bus_changes_ = 0;
  std::optional<io::error> failed_;     // for good, until stop()
  std::optional<error> channel_broken_; // nothing more can be read; failed_ is set too
  bool some_due_ = false;
  bool* destroyed_ = nullptr; // poll()'s, while it runs

  std::uint64_t steps_ = 0;            // counts the set-up packets
  bool step_answered_ = true;          // the last one was
  std::optional<storage_reply> reply_; // to it, if it made sense
};

// One disk. Not moved. Its requests are the controller's: they share its slots and its ring.
class storvsc_disk {
public:
  // Nobody can put another medium in (vtr/drive/drive.hpp).
  static constexpr bool medium_stays = true;

  using transfer_awaiter = io::slot_awaiter<storvsc::transfer_ops>;
  using flush_awaiter = io::slot_awaiter<storvsc::flush_ops>;

  // `controller` outlives the disk.
  storvsc_disk(storvsc& controller, scsi_address address) noexcept
      : controller_(&controller), address_(address) {}
  // No coroutine waits on the disk. Requests of awaiters destroyed earlier go on without it.
  ~storvsc_disk();
  storvsc_disk(const storvsc_disk&) = delete;
  storvsc_disk& operator=(const storvsc_disk&) = delete;

  // Asks what the disk is, and takes requests from then on. `scratch` is 4-aligned, with room
  // for scsi_answer_bytes. To be called again after changed(), to learn the new size, and after
  // the controller's start(). If it is canceled, which is false, or throws, the disk is as it
  // was before, unless it learned that the disk is gone or may be another: then requests are
  // refused as `not_connected` until an open() succeeds.
  // Throws: `invalid_argument` (`bad_shared_memory`) for the scratch; `state_conflict` (closed)
  // if the controller is not running; `io_failure` with the controller's failure, or with
  // storvsc_error's `no_disk`, `not_a_disk`, `not_ready` and `command_failed`;
  // `protocol_failure` (`bad_reply`).
  task<bool> open(lease scratch, io::cancel_token token = {});
  // The same with a page of the machine's.
  // Throws: as above, but for a silent host `io_failure` (`guest_error::disk_silent`);
  // `out_of_space` without memory.
  task<void> open(guest& vm);

  // --- io::block_device ----------------------------------------------------------------
  // Values: canceled, only before the request is sent, as the host takes none back; and
  // no_buffer_space: the controller has no slot, its ring no room, or the disk said that it is
  // busy. Except for a forced write whose flush was refused so, nothing was done then.
  // Throws: what raise_block_failure throws, for `closed` before open() and after the
  // controller's stop(); `not_connected` when the disk or the controller went away;
  // `timed_out`; `read_only`; `out_of_range` if the disk has shrunk; and `io_failure`.
  // The header comment says what may have become of a write that failed.
  [[nodiscard]] io::block_geometry geometry() const noexcept { return geometry_; }
  [[nodiscard]] transfer_awaiter read_blocks(std::uint64_t lba, std::uint32_t count, lease buffer,
                                             io::cancel_token token = {}) noexcept;
  // block_write::fua: the disk's own forced write if it has one, or else a flush after it.
  [[nodiscard]] transfer_awaiter
  write_blocks(std::uint64_t lba, lease data, io::cancel_token token = {},
               io::block_write option = io::block_write::none) noexcept;
  [[nodiscard]] flush_awaiter flush(io::cancel_token token = {}) noexcept;

  [[nodiscard]] scsi_address address() const noexcept { return address_; }
  // The disk has said, since the last open() began, that its size or something else about it
  // changed. It says so only when it is sent a command: one that is not used is not heard of.
  [[nodiscard]] bool changed() const noexcept { return changed_; }
  // What the host said of the last command that did not go well.
  [[nodiscard]] const std::optional<scsi_result>& last_failure() const noexcept {
    return last_failure_;
  }

private:
  friend class storvsc;

  std::optional<io::error> refusal() const noexcept;
  void doubt(bool swapped) noexcept;
  void lose() noexcept;

  storvsc* controller_;
  scsi_address address_;
  io::block_geometry geometry_;
  std::optional<scsi_result> last_failure_;
  std::uint32_t session_ = 0; // the controller's, when it was opened; 0: never
  bool changed_ = false;
  // How often the host said that the disk is gone or may be another, and how much of that count
  // the last open() has dealt with. While they differ no request is taken.
  std::uint32_t swaps_ = 0, swaps_seen_ = 0;
  // Those and the resets. A write that was sent before one and completed after it may be lost.
  std::uint32_t doubts_ = 0;
  // Writes completed that a cache could lose, counted, and how many of them are safe, or known
  // to be lost.
  std::uint64_t writes_ = 0, settled_ = 0;
  // How often some were lost, how much of that count a flush() has told, and writes_ at the
  // last. A flush fails if there was a loss not told when it was asked for. It has told of them
  // all only if it was asked for after the last of the writes lost.
  std::uint32_t losses_ = 0, reported_ = 0;
  std::uint64_t lost_through_ = 0;
};

// The awaiter policies. A transfer's and a flush's failures throw (decision 0096).
struct storvsc::transfer_ops : io::block_failures {
  using backend_type = storvsc_disk;
  using table_type = storvsc::table_type;
  using params_type = transfer_params;
  using result_type = io::completion<std::size_t>;
  static table_type& table(storvsc_disk& disk) noexcept { return disk.controller_->table_; }
  static io::result<bool> submit(storvsc_disk& disk, slot& which,
                                 const params_type& params) noexcept;
  static void cancel(storvsc_disk&, slot&) noexcept {} // it ends when the host completes it
  static result_type finish(storvsc_disk& disk, slot& which) noexcept;
  static result_type fail(io::error why, lease&& buffer) noexcept {
    return {std::unexpected(why), std::move(buffer)};
  }
};
// A flush's, which has no lease.
struct storvsc::flush_ops : io::block_failures {
  struct params_type {};
  using backend_type = storvsc_disk;
  using table_type = storvsc::table_type;
  using result_type = io::outcome<void>;
  static table_type& table(storvsc_disk& disk) noexcept { return disk.controller_->table_; }
  static io::result<bool> submit(storvsc_disk& disk, slot& which, const params_type&) noexcept;
  static void cancel(storvsc_disk&, slot&) noexcept {}
  static result_type finish(storvsc_disk&, slot& which) noexcept;
  static result_type fail(io::error why, lease&&) noexcept { return std::unexpected(why); }
};
// A question's, whose failures are part of its answer.
struct storvsc::question_ops {
  using backend_type = storvsc;
  using table_type = storvsc::table_type;
  using params_type = question_params;
  using result_type = answer;
  static table_type& table(storvsc& controller) noexcept { return controller.table_; }
  static io::result<bool> submit(storvsc& controller, slot& which,
                                 const params_type& params) noexcept;
  static void cancel(storvsc&, slot&) noexcept {}
  static result_type finish(storvsc&, slot& which) noexcept;
  static result_type fail(io::error why, lease&& buffer) noexcept {
    return {.error = why, .buffer = std::move(buffer)};
  }
};

inline storvsc_disk::transfer_awaiter storvsc_disk::read_blocks(std::uint64_t lba,
                                                                std::uint32_t count, lease buffer,
                                                                io::cancel_token token) noexcept {
  return {
      *this, std::move(buffer), {lba, count, storvsc::kind::read, io::block_write::none}, token};
}
inline storvsc_disk::transfer_awaiter storvsc_disk::write_blocks(std::uint64_t lba, lease data,
                                                                 io::cancel_token token,
                                                                 io::block_write option) noexcept {
  return {*this, std::move(data), {lba, 0, storvsc::kind::write, option}, token};
}
inline storvsc_disk::flush_awaiter storvsc_disk::flush(io::cancel_token token) noexcept {
  return {*this, lease{}, {}, token};
}
static_assert(io::block_device<storvsc_disk> && io::event_source<storvsc>);

} // namespace vtr::hyperv
