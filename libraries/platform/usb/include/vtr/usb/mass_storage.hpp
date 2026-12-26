// A USB stick or disk as an io::block_device (decision 0232): the Bulk-Only Transport (USB Mass
// Storage Class Bulk-Only Transport 1.0) carrying the SCSI commands of scsi.hpp, over any
// host_controller.
//
// find_storage() looks in a configuration for an interface of class 08h, subclass 06h (SCSI),
// protocol 50h (bulk-only), alternate 0, with a bulk endpoint each way. start() sets the
// configuration, asks for the number of logical units (a STALL means one), identifies the
// first and calls find_medium(). **Only logical unit 0 is used**; info().units says how many
// there are.
//
// find_medium() waits for the unit to become ready (at most `ready_limit`), reads the capacity
// (the 16-byte command where the medium has 2^32 blocks or more, so 2 TiB is no limit) and the
// write protection. A medium of blocks other than 512 to 4096 bytes is refused (unsupported).
// It may be called again: after start() found no medium, and after the medium was changed.
//
// One command runs at a time (queue depth one). Each is a 31-byte command block, a data stage,
// and a 13-byte status that has to name the command (its tag), say passed or failed, and leave
// a residue of at most what was asked. A stalled data stage is ended by clearing the endpoint's
// halt, and the status is then read; a stalled or empty status is read once more. Anything else
// (another tag, a short status, a phase error, a bus error, a command that took longer than its
// limit, a canceled one) leaves the device in an unknown state: the request fails, and the next
// one first does the reset recovery of 5.3.4 (the class's reset, then both halts cleared).
// What ends that debt: a recovery that succeeds, start(), or detach(). One that fails fails its
// request, and the next request tries again.
//
// A command the unit failed is explained by REQUEST SENSE, kept in last_sense(). A unit
// attention repeats the command, at most `attention_tries` times, except for one that says the
// medium or its capacity changed: that, like a medium that is not there, ends the use of the
// medium, and so does a failed command whose sense cannot be read, since the unit reports a
// change once. Requests then fail with not_connected until find_medium() succeeds, so that a
// file system does not go on over another medium.
//
// A unit whose medium can be taken out (info().id.removable) ends the use of the medium for two
// more reasons, since another card may be in it and nobody says so: it reports a reset, or a
// command broke off for a fault or its limit. Most sticks call themselves so too, though nothing
// can be taken out of them: one such fault costs them a find_medium(). A unit that is not
// removable goes on by itself after both. Not found: a change that is reported just when a
// caller cancels the request.
//
// read_blocks, write_blocks and flush throw as every block device's (concepts.hpp):
// io_failure, its code kept, for a failure of the bus, the device or the medium (io_failure,
// timed_out, not_connected); state_conflict (closed) before start() or after the controller shut
// down, and (read_only) for a write to a protected medium; invalid_argument for a request the
// checks refuse. Values: canceled, and no_buffer_space while another request runs. start() and
// find_medium() return their code.
//
// Writes may be in the device's cache until flush() (SYNCHRONIZE CACHE). A device that does not
// have the command is taken to have no cache (counted, `sync_refused`). A `fua` write is a
// write and a flush.
//
// The device can lose them before that and still answer the flush well. When a write has
// completed since the last good flush, the next flush fails (io_failure; counted, `writes_lost`)
// after: a reset or a power loss that the unit reports, a deferred error, a medium that went, and
// a detach() or another start(), since nobody can say whether the stick kept its power. It fails
// once: what was written before a flush that failed, for any reason, is to be written again. One
// that was canceled has told nothing yet. The driver's own reset recovery (5.3.4) leaves the
// cache alone; a unit that takes it for a reset says so. The next flush is the one to fail on
// another stick, too: the disk cannot tell sticks apart.
//
// Memory: data goes straight between the device and the caller's lease, which has to start at a
// multiple of 64 bytes (a cache line, for controllers that are not coherent). The command, the
// status and the last part of a read that is no whole packet go through the object's own
// buffers. The object therefore outlives every transfer; with a controller that may keep a
// buffer for good (host.hpp) it has static storage. The device given to start() stays where it
// is until detach().
//
// Coroutine frames: each operation is a task, with one for the command and one for its stages
// under it. What a transfer seldom needs has a frame of its own only while it runs, also where
// the compiler puts awaited frames in their caller's (Clang): the reset recovery, the clear of a
// halt, and each step of start() and find_medium(). A frame that is refused throws out_of_space
// from any operation, start() and find_medium() too. The disk can be used after it: a command it
// broke off is recovered by the next request, and find_medium() comes first where ready() says
// so.
//
// The bodies are in detail/mass_storage_impl.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/scsi.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb::msc {

inline constexpr std::uint8_t class_storage = 0x08, subclass_scsi = 0x06, protocol_bulk = 0x50;
inline constexpr std::uint8_t request_reset = 0xff, request_max_unit = 0xfe;
inline constexpr std::uint32_t command_signature = 0x43425355, status_signature = 0x53425355;
inline constexpr std::size_t command_bytes = 31, status_bytes = 13;
inline constexpr std::uint16_t max_bulk_packet = 1024; // super speed

// How long a command may take in all, one that moves blocks or empties the cache, and others.
inline constexpr time::duration data_limit = time::seconds(30);
inline constexpr time::duration command_limit = time::seconds(5);
// How long a unit may take to become ready, and how often it is asked.
inline constexpr time::duration ready_limit = time::seconds(10);
inline constexpr time::duration ready_poll = time::milliseconds(20);
inline constexpr unsigned attention_tries = 4;
inline constexpr std::uint32_t max_transfer_bytes = 65536;

// A bulk-only interface of a configuration, and its endpoints.
struct storage_function {
  std::uint8_t configuration = 0, interface = 0;
  endpoint_descriptor in{}, out{};
};
std::optional<storage_function> find_storage(std::span<const std::byte> config) noexcept;

// The command block wrapper (5.1) for unit 0.
void encode_command(std::span<std::byte, command_bytes> out, std::uint32_t tag, std::uint32_t bytes,
                    direction dir, const scsi::command& block) noexcept;

// The command status wrapper (5.2). Nothing unless it is 13 bytes with the signature.
struct command_status {
  std::uint32_t tag = 0, residue = 0;
  std::uint8_t status = 0; // 0 passed, 1 failed, 2 phase error
};
std::optional<command_status> parse_status(std::span<const std::byte> packet) noexcept;
// Whether `got` answers command `tag` of `bytes` and is meaningful (6.3): passed, or failed.
constexpr bool answers(const command_status& got, std::uint32_t tag, std::uint32_t bytes) noexcept {
  return got.tag == tag && got.status <= 1 && got.residue <= bytes;
}

// What a disk is and holds: the unit's since start(), the medium's since find_medium().
struct storage_info {
  scsi::identity id{};
  std::uint8_t units = 1;    // logical units; only the first is used
  scsi::capacity capacity{}; // of the medium
  bool write_protected = false;
};

// Counts since the object was made.
struct storage_stats {
  std::uint64_t commands = 0;
  std::uint64_t blocks_read = 0, blocks_written = 0;
  std::uint64_t failed = 0;            // commands whose status was failed
  std::uint64_t halts = 0;             // stalled endpoints cleared within a command
  std::uint64_t bad_status = 0;        // a status that is short, stale or a phase error
  std::uint64_t timeouts = 0;          // commands over their limit
  std::uint64_t recoveries = 0;        // reset recoveries that succeeded
  std::uint64_t failed_recoveries = 0; // and that did not
  std::uint64_t attentions = 0;        // commands repeated after a unit attention
  std::uint64_t media_lost = 0;        // a medium taken out or changed
  std::uint64_t sync_refused = 0;      // SYNCHRONIZE CACHE is not a command of the device
  std::uint64_t writes_lost = 0;       // flushes failed since the device may have lost writes
  std::uint64_t refused_busy = 0;      // requests while another ran
};

// The stick as a block device (above). `host` and `timers` outlive it.
template <host_controller H, io::timer_service T>
class disk {
public:
  disk(H& host, T& timers) noexcept : h_(&host), timers_(&timers) {}
  disk(const disk&) = delete;
  disk& operator=(const disk&) = delete;
  // The controller has the address of the pipes and the buffers of the request that runs.
  ~disk() {
    if (busy_) [[unlikely]]
      vtr::panic("usb: a disk was destroyed while a request ran (await the request first)");
  }

  // Brings up `function` of `on`, as enumerate() left it: the bus reset before it ended
  // whatever command an earlier start() left. Errors: the requests' (host.hpp); timed_out;
  // unsupported for a unit that is not a disk; invalid_argument for endpoints whose packet size
  // is no power of two from 8 to 1024; all of these leave attached() false. find_medium()'s
  // leave it true.
  task<io::result<void>> start(usb::device& on, storage_function function, io::cancel_token stop);

  // Looks for a medium and makes the disk ready() with its size. not_connected: there is none.
  // timed_out: the unit did not become ready. closed: not attached(). no_buffer_space: a
  // request runs.
  task<io::result<void>> find_medium(io::cancel_token stop);

  // Forgets the device: it is gone, or another start() follows. No request may be running (one
  // on a device that is gone ends by itself).
  void detach() noexcept;

  // Whether the device answers a request (GET_STATUS) within `limit`: a failed command alone does
  // not say whether the device is still plugged in. False too while a request runs, whose buffer
  // this one needs. Other requests are refused meanwhile.
  [[gnu::noinline]] task<bool> present(time::duration limit);

  [[nodiscard]] bool attached() const noexcept { return dev_ != nullptr; }
  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const storage_info& info() const noexcept { return info_; }
  [[nodiscard]] const storage_stats& stats() const noexcept { return stats_; }
  // Why the last command failed, if the unit said so.
  [[nodiscard]] const std::optional<scsi::sense>& last_sense() const noexcept { return sense_; }

  using transfer = task_awaiter<io::completion<std::size_t>>;
  io::block_geometry geometry() const noexcept;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    return transfer(read(lba, count, std::move(buffer), stop));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    return transfer(write(lba, std::move(data), stop, how));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token stop = {}) {
    return task_awaiter<io::outcome<void>>(empty_cache(stop));
  }

private:
  // The bodies of the three above.
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop);
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write how);
  task<io::outcome<void>> empty_cache(io::cancel_token stop);

  // A command and its data stage. IN data is appended to `data`, or without one kept in
  // `answer_`; OUT data is `data`'s active region.
  struct request {
    scsi::command command{};
    direction dir = direction::in;
    std::uint32_t bytes = 0;
    vtr::lease* data = nullptr;
    time::duration limit = command_limit;
  };
  // How a command ended whose status arrived.
  struct ending {
    bool passed = false;
    std::uint32_t moved = 0;
  };

  // The writes completed since the last good flush: there are none; they are in the device's
  // cache, or on the medium; or some may be lost, which no flush has told yet.
  enum class cached : std::uint8_t { nothing, writes, lost };

  // `busy_` while a request runs, however it ends (a frame that is refused throws).
  class running {
  public:
    explicit running(disk& d) noexcept : disk_(&d) { d.busy_ = true; }
    running(const running&) = delete;
    running& operator=(const running&) = delete;
    ~running() { disk_->busy_ = false; }

  private:
    disk* disk_;
  };

  // The command again while the unit has attentions; the bytes moved. Failures by their sense:
  // not_connected (no medium, or another one), read_only, unsupported (an illegal request),
  // io_failure.
  task<io::result<std::uint32_t>> run(request q, io::cancel_token stop);
  // One command under its limit, after the reset recovery if one is due.
  task<io::result<ending>> exchange(request q, io::cancel_token stop);
  task<io::result<ending>> stages(const request& q, io::cancel_token stop);
  // The bytes the data stage moved; what a STALL ended is no failure.
  task<io::result<std::uint32_t>> data_in(const request& q, io::cancel_token stop);
  task<io::result<std::uint32_t>> data_out(const request& q, io::cancel_token stop);
  task<io::result<command_status>> status(io::cancel_token stop);
  // `noinline`, here and below, keeps Clang from putting the frame of one that is made into a
  // variable in its caller's (a call that is inlined it may put there).
  [[gnu::noinline]] task<io::result<void>> clear(pipe& p, io::cancel_token stop);
  [[gnu::noinline]] task<io::result<void>> recover(io::cancel_token stop);
  // The medium is gone, another one, or not known to be the same: find_medium() comes first.
  void lose_medium() noexcept {
    stats_.media_lost += ready_;
    ready_ = false;
    lose_writes();
  }
  // The device may have lost what was written since the last good flush.
  void lose_writes() noexcept {
    if (cache_ == cached::writes)
      cache_ = cached::lost;
  }
  // The code of a failed command whose sense is `sense_`; nothing if it goes again.
  std::optional<io::error> judge() noexcept;
  // find_medium()'s steps: ready, its capacity, its write protection.
  task<io::result<void>> become_ready(io::cancel_token stop);
  task<io::result<void>> measure(io::cancel_token stop);
  task<io::result<void>> read_protection(io::cancel_token stop);
  [[gnu::noinline]] task<io::result<void>> bring_up(storage_function f, io::cancel_token stop);
  task<io::result<void>> sync(io::cancel_token stop);
  // Why no request can start, if none can.
  std::optional<io::error> refusal() noexcept;

  H* h_;
  T* timers_;
  device* dev_ = nullptr;
  pipe in_{}, out_{};
  std::uint8_t interface_ = 0;
  std::uint32_t tag_ = 0;
  bool busy_ = false;     // a request runs
  bool ready_ = false;    // a medium of info_.capacity is there
  bool recovery_ = false; // the device's state is unknown: recover() comes first
  cached cache_ = cached::nothing;
  std::optional<scsi::sense> sense_;
  storage_info info_{};
  storage_stats stats_{};
  std::array<std::byte, scsi::inquiry_bytes> answer_{}; // the start of the last small answer
  static_storage<64, 64> command_{};
  static_storage<max_bulk_packet, 64> reply_{};
};

} // namespace vtr::usb::msc

#include <vtr/usb/detail/mass_storage_impl.hpp> // IWYU pragma: export
