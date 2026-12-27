// virtio-blk driver (VIRTIO 1.2 section 5.2): the no-OS implementation of io::block_device
// (decision 0051), generic over a transport and a DMA domain. One request queue.
//
// A request is three descriptors from a fixed triple (header, data, status; a flush is
// header and status): the 16-byte header and the status byte live in a per-triple record
// in the driver's DMA memory, the data is the caller's lease, mapped for the transfer
// (dma_read_direction to read, to_device to write) and unmapped when the device returns it.
// Requests in flight: min(QueueDepth, queue size / 3). Each is an io::op_table slot, so a
// completion for an operation whose awaiter is gone still finds its lease and releases it
// only then; used entries naming a triple not in flight are counted and ignored.
//
// Sectors: the header and the configuration's capacity count 512-byte sectors whatever
// the block size (5.2.4, 5.2.6); with VIRTIO_BLK_F_BLK_SIZE the block size is blk_size (a
// power of two from 512 to 64 KiB, else 512), and LBAs are converted. Durability:
// VIRTIO_BLK_F_FLUSH means a write-back cache (5.2.5) and flush() sends VIRTIO_BLK_T_FLUSH;
// without it the device is write-through and flush() completes at once. virtio-blk has no
// FUA: a FUA write is the write, then a flush, before it completes. Read-only devices
// (VIRTIO_BLK_F_RO) refuse writes with read_only.
//
// The device's answer is checked: a status other than OK is io_failure (IOERR, or a value
// the spec does not define, counted in bad_status) or unsupported (UNSUPP); a used length
// shorter than the data and status a read needs (or the status alone) is io_failure.
// Cancellation is not forwarded: a virtio-blk request cannot be withdrawn, so a canceled
// operation completes when the device answers. A device that stops answering is recovered
// with shutdown() (reset, then every operation fails with error::closed), which
// virtio::timed_disk (timed_disk.hpp) does by itself after a time; one that sets
// DEVICE_NEEDS_RESET is found by check_device() (call it on a configuration-change
// interrupt or a timer), which does the same with io_failure.
//
// Throws (decision 0096; README, Errors): read, write and flush throw from the awaiter's
// await_resume, with the lease back in its pool first: `io_failure` for IOERR, a bad
// status byte, a short used length and NEEDS_RESET; `invalid_argument` (`unsupported`)
// for UNSUPP and (`invalid_argument`) for a request the checks refuse; `state_conflict`
// (`read_only`) for a write to an RO device and (`closed`) after shutdown(). Values: the
// bytes moved, `canceled`, and `no_buffer_space` for a full queue or a lease the domain
// cannot map. init() returns std::expected<void, blk_init_error>.
//
// Negotiated when offered: VERSION_1 (required), BLK_SIZE, SIZE_MAX (bounds one transfer;
// one below the block size is refused at init), SEG_MAX (a request has one data segment,
// so a seg_max of 0 is refused at init), RO, FLUSH, RING_EVENT_IDX (cfg).
// Not negotiated: CONFIG_WCE (the cache mode follows FLUSH), MQ, DISCARD, WRITE_ZEROES,
// SECURE_ERASE, ZONED, INDIRECT_DESC, GEOMETRY, TOPOLOGY, LIFETIME.
//
// The member functions' bodies are in detail/blk_impl.hpp, included at the end.
#pragma once

#include <bit>
#include <cstring>
#include <expected>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio {

namespace blk_feature {
inline constexpr std::uint64_t size_max = std::uint64_t{1} << 1;
inline constexpr std::uint64_t seg_max = std::uint64_t{1} << 2;
inline constexpr std::uint64_t ro = std::uint64_t{1} << 5;
inline constexpr std::uint64_t blk_size = std::uint64_t{1} << 6;
inline constexpr std::uint64_t flush = std::uint64_t{1} << 9;
inline constexpr std::uint64_t config_wce = std::uint64_t{1} << 11;
} // namespace blk_feature
// Request types and status values (5.2.6).
namespace blk_req {
inline constexpr std::uint32_t in = 0, out = 1, flush = 4;
inline constexpr std::uint8_t ok = 0, ioerr = 1, unsupp = 2;
} // namespace blk_req
// Configuration offsets (5.2.4).
namespace blk_cfg {
inline constexpr std::uint16_t capacity = 0, size_max = 8, seg_max = 12, blk_size = 20;
}
inline constexpr std::uint16_t blk_max_queue = 1024;

struct blk_config {
  std::uint16_t queue_size = 128;   // a power of two, at most blk_max_queue
  std::uint16_t vector = no_vector; // MSI-X entry for completions (no_vector: polled)
  bool event_idx = true;            // negotiate VIRTIO_F_RING_EVENT_IDX if offered
  // The largest transfer offered to callers (geometry().max_transfer_blocks), further
  // bounded by the device's size_max.
  std::uint32_t max_transfer_bytes = 1u << 20;

  // Whether init takes it as it is written. Otherwise init rounds queue_size down to one that is
  // valid, or fails for one below 4, and offers one block at least.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return queue_size >= 4 && queue_size <= blk_max_queue && std::has_single_bit(queue_size) &&
           max_transfer_bytes >= 512;
  }
};

struct blk_stats {
  std::uint64_t reads = 0, writes = 0, flushes = 0, fua_flushes = 0, notifications = 0,
                io_errors = 0, // IOERR from the device
      unsupported = 0,         // UNSUPP from the device
      bad_status = 0,          // a status value the spec does not define
      short_used = 0,          // a used length too short for what the request needs
      bad_used = 0,            // used entries naming no request in flight
      dma_map_failures = 0,    // requests refused: the lease could not be mapped
      needs_reset = 0;         // the device set DEVICE_NEEDS_RESET and was stopped
};

enum class blk_init_error : std::uint8_t {
  reset_timeout,
  no_version_1,
  features_rejected,
  queue_unavailable,
  no_memory,
  vector_rejected,
  config_unstable, // the configuration generation kept changing while it was read
  bad_geometry     // a capacity of zero blocks, size_max below a block, or seg_max 0
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(blk_init_error why) noexcept {
  switch (why) {
  case blk_init_error::reset_timeout:
    return "the disk does not answer";
  case blk_init_error::no_version_1:
    return "the disk is of a kind from before virtio 1.0";
  case blk_init_error::features_rejected:
    return "the disk refuses what it offered itself";
  case blk_init_error::queue_unavailable:
    return "the disk has no queue for requests";
  case blk_init_error::no_memory:
    return "there is too little memory for the rings, or none that the disk can reach";
  case blk_init_error::vector_rejected:
    return "the disk does not take the interrupt";
  case blk_init_error::config_unstable:
    return "the disk's description keeps changing while it is read";
  case blk_init_error::bad_geometry:
    return "the disk has no blocks, or does not take a whole one at a time";
  }
  return "unknown error";
}

inline constexpr unsigned blk_config_read_attempts = 100;

// A device that nobody watches: it has no code or state for the time of each request, which
// virtio::timed_disk (timed_disk.hpp) adds, nor for what a write may have lost, which
// virtio::disk (disk.hpp) does.
struct unwatched {
  static constexpr bool watches = false;
  static constexpr bool counts_writes = false;
  using owner = unwatched;             // who may call the private functions
  using account_type = unwatched;      // who counts writes
  using failures = io::block_failures; // what a request throws (vtr/io/block.hpp)
};

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth = 32,
          class Watch = unwatched>
class blk_device {
  static_assert(Dma::coherent, "virtio::blk_device needs a cache-coherent DMA domain");
  static_assert(QueueDepth >= 1 && QueueDepth <= blk_max_queue / 3);
  friend typename Watch::owner;

  enum class kind : std::uint8_t { read, write, flush };
  struct payload {
    std::uint16_t triple = 0;
    kind k = kind::read;
    bool fua = false;      // a write that is followed by a flush before it completes
    bool flushing = false; // the FUA write's flush is in flight
    bool mapped = false;   // the lease is mapped for the device
    std::uint32_t bytes = 0;
  };
  using table_type = io::op_table<payload, QueueDepth>;
  using slot = typename table_type::slot;
  struct params {
    std::uint64_t lba;
    std::uint32_t count;
    kind k;
    io::block_write option;
  };
  struct ops_common : Watch::failures { // throws: decision 0096, README's Errors
    using backend_type = blk_device;
    using table_type = blk_device::table_type;
    using params_type = params;
    static table_type& table(blk_device& d) noexcept { return d.table_; }
    static io::result<bool> submit(blk_device& d, slot& s, const params& p) noexcept {
      return d.submit(s, p);
    }
    static void cancel(blk_device&, slot&) noexcept {} // a request cannot be withdrawn
  };

public:
  // Nobody can put another medium in (vtr/drive/drive.hpp).
  static constexpr bool medium_stays = true;

  struct transfer_ops : ops_common {
    using result_type = io::completion<std::size_t>;
    static result_type finish(blk_device&, slot& s) noexcept;
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e), std::move(l)};
    }
  };
  struct flush_ops : ops_common {
    using result_type = io::result<void>;
    static result_type finish(blk_device&, slot& s) noexcept;
    static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
  };

  static constexpr std::size_t record_bytes = 32; // header (16), status (1), padding
  // DMA bytes init needs for a queue of `qsize`: the ring, then one record per request.
  static constexpr std::size_t memory_needed(std::uint16_t qsize) noexcept {
    return split_queue::bytes_needed(qsize) + QueueDepth * record_bytes;
  }

  blk_device() noexcept = default;
  blk_device(const blk_device&) = delete;
  blk_device& operator=(const blk_device&) = delete;
  ~blk_device() { shutdown(); }

  // Initializes the device (VIRTIO 1.2 3.1.1, 5.2.5). `mem`: DMA memory of at least
  // memory_needed(cfg.queue_size) bytes, 64-byte aligned. A device that an earlier init
  // started is shut down first, as shutdown() does it.
  std::expected<void, blk_init_error> init(T& t, Dma& dma, std::span<std::byte> mem,
                                           const blk_config& cfg) noexcept;

  // --- io::block_device ------------------------------------------------------------------
  [[nodiscard]] io::block_geometry geometry() const noexcept { return g_; }
  io::slot_awaiter<transfer_ops> read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                                             io::cancel_token t = {}) noexcept {
    return {*this, std::move(l), params{lba, count, kind::read, io::block_write::none}, t};
  }
  io::slot_awaiter<transfer_ops> write_blocks(std::uint64_t lba, vtr::lease l,
                                              io::cancel_token t = {},
                                              io::block_write o = io::block_write::none) noexcept {
    return {*this, std::move(l), params{lba, 0, kind::write, o}, t};
  }
  io::slot_awaiter<flush_ops> flush(io::cancel_token t = {}) noexcept {
    return {*this, vtr::lease{}, params{0, 0, kind::flush, io::block_write::none}, t};
  }

  // --- io::event_source: takes the device's answers ---------------------------------------
  bool poll() noexcept;

  // A device that set DEVICE_NEEDS_RESET is reset; every request in flight fails with
  // io_failure (resumed from here). True if that happened.
  bool check_device() noexcept;
  // Resets the device (stopping its DMA), then fails every request in flight with
  // error::closed (resumed from here) and releases the DMA memory. Later requests fail
  // with closed.
  void shutdown() noexcept;

  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] std::uint64_t features() const noexcept { return features_; }
  [[nodiscard]] const blk_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }
  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }

private:
  dma_addr static_dma(const std::byte* p) const noexcept {
    return dma_addr{mem_dma_.value + static_cast<std::uint64_t>(p - mem_.data())};
  }
  std::byte* record(std::uint16_t t) const noexcept {
    return records_ + std::size_t{t} * record_bytes;
  }
  static constexpr std::int64_t err(io::error e) noexcept { return -static_cast<std::int64_t>(e); }

  std::expected<void, blk_init_error> read_geometry(const blk_config& cfg) noexcept;

  io::result<bool> submit(slot& s, const params& p) noexcept;

  // Builds triple t's chain and makes it available.
  void post(std::uint16_t t, std::uint32_t type, std::uint64_t sector, std::uint32_t bytes,
            bool device_writes) noexcept;

  void complete_used(const used_elem& e) noexcept;
  // Tells a Watch that counts writes what the disk answered.
  void count_answer(std::uint16_t triple, const payload& asked, std::int64_t result) noexcept;

  // Resets the device, then fails every request in flight with `e`.
  void stop(io::error e) noexcept;
  std::unexpected<blk_init_error> fail(blk_init_error e) noexcept;

  T* t_ = nullptr;
  Dma* dma_ = nullptr;
  std::span<std::byte> mem_{};
  dma_addr mem_dma_{};
  dma_addr data_dma_{};
  std::byte* records_ = nullptr;
  split_queue q_{};
  std::uint64_t features_ = 0;
  io::block_geometry g_{};
  std::uint8_t sector_shift_ = 0;
  bool running_ = false;
  std::uint16_t triples_ = 0;
  std::uint16_t free_count_ = 0;
  std::uint16_t free_[QueueDepth]{};
  io::op_id owner_[QueueDepth]{};
  bool in_use_[QueueDepth]{};
  table_type table_;
  blk_stats stats_{};
  [[no_unique_address]] Watch watch_;
};

} // namespace vtr::virtio

#include <vtr/virtio/detail/blk_impl.hpp> // IWYU pragma: export
