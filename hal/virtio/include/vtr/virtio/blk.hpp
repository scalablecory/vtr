// virtio-blk driver (VIRTIO 1.2 section 5.2): the no-OS implementation of io::block_device
// (decision 0051), generic over a transport and a DMA domain. One request queue.
//
// A request is three descriptors from a fixed triple (header, data, status; a flush is
// header and status): the 16-byte header and the status byte live in a per-triple record
// in the driver's DMA memory, the data is the caller's lease, mapped for the transfer
// (from_device to read, to_device to write) and unmapped when the device returns it.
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
// with shutdown() (reset, then every operation fails with error::closed); one that sets
// DEVICE_NEEDS_RESET is found by check_device() (call it on a configuration-change
// interrupt or a timer), which does the same with io_failure.
//
// Errors (decision 0096; concepts.hpp's block_device): read_blocks, write_blocks and flush
// throw from their awaiter's await_resume, never from the completion path (poll(),
// check_device() and shutdown() stay noexcept): io_failure (io_failure) for the answers
// above, invalid_argument (unsupported) for UNSUPP, invalid_argument (invalid_argument) for
// a request the checks refuse, state_conflict (read_only) for a write to a read-only
// device, state_conflict (closed) once the device was stopped. Values: the bytes moved,
// canceled, and no_buffer_space for a full queue or a DMA mapping the domain refused (both
// free again as requests complete). The lease is back in its pool when the failure is
// thrown. init() keeps its std::expected<void, blk_init_error> until 13j's E9 converts the
// virtio transports. vtr/virtio/legacy.hpp has the old form.
//
// Negotiated when offered: VERSION_1 (required), BLK_SIZE, SIZE_MAX (bounds one transfer;
// one below the block size is refused at init), SEG_MAX (a request has one data segment,
// so a seg_max of 0 is refused at init), RO, FLUSH, RING_EVENT_IDX (cfg).
// Not negotiated: CONFIG_WCE (the cache mode follows FLUSH), MQ, DISCARD, WRITE_ZEROES,
// SECURE_ERASE, ZONED, INDIRECT_DESC, GEOMETRY, TOPOLOGY, LIFETIME.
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

inline constexpr unsigned blk_config_read_attempts = 100;

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth = 32>
class blk_device {
  static_assert(Dma::coherent, "virtio::blk_device needs a cache-coherent DMA domain");
  static_assert(QueueDepth >= 1 && QueueDepth <= blk_max_queue / 3);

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
  // Converted (decision 0096): failures throw through io::raise_block_failure.
  struct ops_common : io::block_failures {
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
  struct transfer_ops : ops_common {
    using result_type = io::completion<std::size_t>;
    static result_type finish(blk_device&, slot& s) noexcept {
      if (s.result < 0)
        return {std::unexpected(static_cast<io::error>(-s.result)), std::move(s.buffer)};
      if (s.payload.k == kind::read)
        s.buffer.commit(static_cast<std::uint32_t>(s.result));
      return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e), std::move(l)};
    }
  };
  struct flush_ops : ops_common {
    using result_type = io::result<void>;
    static result_type finish(blk_device&, slot& s) noexcept {
      if (s.result < 0)
        return std::unexpected(static_cast<io::error>(-s.result));
      return {};
    }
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
  // memory_needed(cfg.queue_size) bytes, 64-byte aligned.
  std::expected<void, blk_init_error> init(T& t, Dma& dma, std::span<std::byte> mem,
                                           const blk_config& cfg) noexcept {
    if (!t.reset())
      return std::unexpected(blk_init_error::reset_timeout);
    t_ = &t;
    dma_ = &dma;
    t.set_status(status::acknowledge);
    t.set_status(status::acknowledge | status::driver);
    const std::uint64_t offered = t.device_features();
    if (!(offered & feature::version_1))
      return fail(blk_init_error::no_version_1);
    std::uint64_t wanted = feature::version_1 | blk_feature::size_max | blk_feature::seg_max |
                           blk_feature::ro | blk_feature::blk_size | blk_feature::flush;
    if (cfg.event_idx)
      wanted |= feature::ring_event_idx;
    features_ = offered & wanted;
    t.set_driver_features(features_);
    t.set_status(status::acknowledge | status::driver | status::features_ok);
    if (!(t.status() & status::features_ok))
      return fail(blk_init_error::features_rejected);

    std::uint16_t n =
        std::bit_floor(cfg.queue_size > blk_max_queue ? blk_max_queue : cfg.queue_size);
    const std::uint16_t m = t.queue_max(0);
    if (m == 0)
      return fail(blk_init_error::queue_unavailable);
    while (n > m)
      n = static_cast<std::uint16_t>(n / 2);
    if (n < 4 || mem.size() < memory_needed(n))
      return fail(blk_init_error::no_memory);
    if (const auto a = dma.map_static(mem)) {
      mem_ = mem;
      mem_dma_ = *a;
    } else
      return fail(blk_init_error::no_memory);
    const std::size_t qbytes = split_queue::bytes_needed(n);
    q_.init(mem.subspan(0, qbytes), n);
    q_.use_event_idx((features_ & feature::ring_event_idx) != 0);
    q_.set_interrupts(true);
    records_ = mem.data() + qbytes;
    std::memset(records_, 0, QueueDepth * record_bytes);
    triples_ = static_cast<std::uint16_t>(n / 3 < QueueDepth ? n / 3 : QueueDepth);
    free_count_ = 0;
    for (std::uint16_t i = triples_; i > 0; --i)
      free_[free_count_++] = static_cast<std::uint16_t>(i - 1);
    if (!t.setup_queue(0, n, static_dma(q_.desc_area()), static_dma(q_.avail_area()),
                       static_dma(q_.used_area()), cfg.vector)) {
      t.enable_queue(0);
      return fail(blk_init_error::vector_rejected);
    }
    t.enable_queue(0);

    if (auto g = read_geometry(cfg); !g)
      return fail(g.error());
    t.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
    running_ = true;
    return {};
  }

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
  bool poll() noexcept {
    if (!running_ || !q_.has_used())
      return false;
    bool any = false;
    for (std::uint16_t n = q_.used_count(); n > 0 && running_; --n) {
      const used_elem e = q_.pop_used();
      any = true;
      complete_used(e);
    }
    return any;
  }

  // A device that set DEVICE_NEEDS_RESET is reset; every request in flight fails with
  // io_failure (resumed from here). True if that happened.
  bool check_device() noexcept {
    if (!running_ || !(t_->status() & status::needs_reset))
      return false;
    ++stats_.needs_reset;
    stop(io::error::io_failure);
    return true;
  }
  // Resets the device (stopping its DMA), then fails every request in flight with
  // error::closed (resumed from here) and releases the DMA memory. Later requests fail
  // with closed.
  void shutdown() noexcept {
    if (t_ == nullptr)
      return;
    stop(io::error::closed);
  }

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

  std::expected<void, blk_init_error> read_geometry(const blk_config& cfg) noexcept {
    std::uint64_t sectors = 0;
    std::uint32_t bsize = 512, size_max = 0, seg_max = 1;
    bool stable = false;
    for (unsigned attempt = 0; attempt < blk_config_read_attempts && !stable; ++attempt) {
      const std::uint8_t before = t_->config_generation();
      sectors = t_->config32(blk_cfg::capacity) |
                (std::uint64_t{t_->config32(blk_cfg::capacity + 4)} << 32);
      if (features_ & blk_feature::blk_size)
        bsize = t_->config32(blk_cfg::blk_size);
      if (features_ & blk_feature::size_max)
        size_max = t_->config32(blk_cfg::size_max);
      if (features_ & blk_feature::seg_max)
        seg_max = t_->config32(blk_cfg::seg_max);
      stable = t_->config_generation() == before;
    }
    if (!stable)
      return std::unexpected(blk_init_error::config_unstable);
    if (bsize < 512 || bsize > 65536 || !std::has_single_bit(bsize))
      bsize = 512; // not a block size the contract allows: the sector size
    g_.block_size = bsize;
    sector_shift_ = static_cast<std::uint8_t>(std::countr_zero(bsize) - 9);
    g_.block_count = sectors >> sector_shift_;
    if (g_.block_count == 0)
      return std::unexpected(blk_init_error::bad_geometry);
    // Each request has one data segment (5.2.6.1): it must be allowed one, of a block at
    // least. size_max 0 is read as no limit.
    if (seg_max == 0 || (size_max != 0 && size_max < bsize))
      return std::unexpected(blk_init_error::bad_geometry);
    std::uint32_t max_bytes = cfg.max_transfer_bytes;
    if (size_max != 0 && size_max < max_bytes)
      max_bytes = size_max;
    g_.max_transfer_blocks = max_bytes / bsize ? max_bytes / bsize : 1;
    g_.buffer_alignment = 1;
    g_.queue_depth = triples_;
    g_.read_only = (features_ & blk_feature::ro) != 0;
    g_.volatile_cache = (features_ & blk_feature::flush) != 0;
    g_.native_fua = false;
    return {};
  }

  io::result<bool> submit(slot& s, const params& p) noexcept {
    s.payload.k = p.k;
    if (!running_)
      return std::unexpected(io::error::closed);
    if (p.k == kind::flush) {
      ++stats_.flushes;
      if (!(features_ & blk_feature::flush)) {
        s.result = 0; // write-through: nothing to flush
        return true;
      }
    } else if (p.k == kind::read) {
      auto bytes = io::check_block_read(g_, p.lba, p.count, s.buffer);
      if (!bytes)
        return std::unexpected(bytes.error());
      s.payload.bytes = *bytes;
    } else {
      auto count = io::check_block_write(g_, p.lba, s.buffer);
      if (!count)
        return std::unexpected(count.error());
      s.payload.bytes = s.buffer.size();
      s.payload.fua = p.option == io::block_write::fua && (features_ & blk_feature::flush);
    }
    if (free_count_ == 0)
      return std::unexpected(io::error::no_buffer_space);
    if (p.k != kind::flush) {
      const auto dir = p.k == kind::read ? machine::dma_direction::from_device
                                         : machine::dma_direction::to_device;
      // The device sees the spare region (read) or the active region (write): map the
      // lease as it is, then offset into it.
      const auto a = dma_->map(s.buffer, dir);
      if (!a) {
        ++stats_.dma_map_failures;
        return std::unexpected(io::error::no_buffer_space);
      }
      s.payload.mapped = true;
      const std::byte* start =
          p.k == kind::read ? s.buffer.spare().data() : s.buffer.bytes().data();
      data_dma_ = dma_addr{a->value +
                           static_cast<std::uint64_t>(start - machine::dma_range(s.buffer).data())};
      ++(p.k == kind::read ? stats_.reads : stats_.writes);
    }
    const std::uint16_t t = free_[--free_count_];
    s.payload.triple = t;
    owner_[t] = table_.id_of(s);
    in_use_[t] = true;
    post(t,
         p.k == kind::flush  ? blk_req::flush
         : p.k == kind::read ? blk_req::in
                             : blk_req::out,
         p.lba << sector_shift_, s.payload.bytes, p.k == kind::read);
    return false;
  }

  // Builds triple t's chain and makes it available.
  void post(std::uint16_t t, std::uint32_t type, std::uint64_t sector, std::uint32_t bytes,
            bool device_writes) noexcept {
    std::byte* rec = record(t);
    std::memcpy(rec, &type, 4);
    std::memset(rec + 4, 0, 4);
    std::memcpy(rec + 8, &sector, 8);
    rec[16] = std::byte{0xff}; // not a status the device may write: an unwritten status fails
    const auto head = static_cast<std::uint16_t>(3 * t);
    desc& h = q_.descriptor(head);
    h = {static_dma(rec).value, 16, desc_next, static_cast<std::uint16_t>(head + 1)};
    if (type == blk_req::flush) {
      q_.descriptor(head + 1) = {static_dma(rec + 16).value, 1, desc_write, 0};
    } else {
      q_.descriptor(head +
                    1) = {data_dma_.value, bytes,
                          static_cast<std::uint16_t>(desc_next | (device_writes ? desc_write : 0)),
                          static_cast<std::uint16_t>(head + 2)};
      q_.descriptor(head + 2) = {static_dma(rec + 16).value, 1, desc_write, 0};
    }
    q_.publish(head);
    if (q_.needs_notify()) {
      ++stats_.notifications;
      t_->notify(0);
    }
  }

  void complete_used(const used_elem& e) noexcept {
    if (e.id % 3 != 0 || e.id / 3 >= triples_ || !in_use_[e.id / 3]) {
      ++stats_.bad_used;
      return;
    }
    const auto t = static_cast<std::uint16_t>(e.id / 3);
    slot* s = table_.lookup(owner_[t]);
    if (s == nullptr) { // cannot happen while in_use_ (the slot is freed only through here)
      ++stats_.bad_used;
      return;
    }
    payload& p = s->payload;
    const auto st =
        std::to_integer<std::uint8_t>(*reinterpret_cast<volatile const std::byte*>(record(t) + 16));
    const std::uint32_t need = (p.k == kind::read && !p.flushing ? p.bytes : 0) + 1;
    std::int64_t result = p.k == kind::flush || p.flushing ? 0 : std::int64_t{p.bytes};
    if (st == blk_req::ok && e.len < need) {
      ++stats_.short_used;
      result = err(io::error::io_failure);
    } else if (st == blk_req::ioerr) {
      ++stats_.io_errors;
      result = err(io::error::io_failure);
    } else if (st == blk_req::unsupp) {
      ++stats_.unsupported;
      result = err(io::error::unsupported);
    } else if (st != blk_req::ok) {
      ++stats_.bad_status;
      result = err(io::error::io_failure);
    }
    if (p.mapped) {
      dma_->unmap(s->buffer, p.k == kind::read ? machine::dma_direction::from_device
                                               : machine::dma_direction::to_device);
      p.mapped = false;
    }
    if (p.fua && !p.flushing && result >= 0) { // the write is done: now its flush
      p.flushing = true;
      ++stats_.fua_flushes;
      post(t, blk_req::flush, 0, 0, false);
      return;
    }
    if (p.flushing && result >= 0)
      result = p.bytes;
    in_use_[t] = false;
    free_[free_count_++] = t;
    if (auto h = table_.complete(owner_[t], result))
      h.resume();
  }

  // Resets the device, then fails every request in flight with `e`.
  void stop(io::error e) noexcept {
    if (!t_->reset())
      panic("virtio-blk: the device did not reset; its buffers cannot be released");
    running_ = false;
    for (std::uint16_t t = 0; t < triples_; ++t) {
      if (!in_use_[t])
        continue;
      in_use_[t] = false;
      slot* s = table_.lookup(owner_[t]);
      if (s == nullptr)
        continue;
      if (s->payload.mapped) {
        dma_->unmap(s->buffer, s->payload.k == kind::read ? machine::dma_direction::from_device
                                                          : machine::dma_direction::to_device);
        s->payload.mapped = false;
      }
      if (auto h = table_.complete(owner_[t], err(e)))
        h.resume();
    }
    free_count_ = 0;
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    t_ = nullptr;
  }
  std::unexpected<blk_init_error> fail(blk_init_error e) noexcept {
    if (!t_->reset())
      panic("virtio-blk: the device did not reset");
    t_->set_status(status::failed);
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    t_ = nullptr;
    return std::unexpected(e);
  }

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
};

} // namespace vtr::virtio
