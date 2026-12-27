// The bodies of virtio::blk_device's member functions (vtr/virtio/blk.hpp, which declares
// them with their contracts). Part of blk.hpp, which includes it at its end; included
// first, it includes blk.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/virtio/blk.hpp> // IWYU pragma: keep

namespace vtr::virtio {

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
auto blk_device<T, Dma, QueueDepth, Watch>::transfer_ops::finish(blk_device&, slot& s) noexcept
    -> result_type {
  if (s.result < 0)
    return {std::unexpected(static_cast<io::error>(-s.result)), std::move(s.buffer)};
  if (s.payload.k == kind::read)
    s.buffer.commit(static_cast<std::uint32_t>(s.result));
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
auto blk_device<T, Dma, QueueDepth, Watch>::flush_ops::finish(blk_device&, slot& s) noexcept
    -> result_type {
  if (s.result < 0)
    return std::unexpected(static_cast<io::error>(-s.result));
  return {};
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<void, blk_init_error>
blk_device<T, Dma, QueueDepth, Watch>::init(T& t, Dma& dma, std::span<std::byte> mem,
                                            const blk_config& cfg) noexcept {
  shutdown(); // of an earlier init's device, which would go on writing to the old buffers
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

  std::uint16_t n = std::bit_floor(cfg.queue_size > blk_max_queue ? blk_max_queue : cfg.queue_size);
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

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool blk_device<T, Dma, QueueDepth, Watch>::poll() noexcept {
  if (!running_ || !q_.has_used())
    return false;
  bool any = false;
  // Who is resumed may start the device again: its new queue has no answers yet.
  for (std::uint16_t n = q_.used_count(); n > 0 && running_ && q_.has_used(); --n) {
    const used_elem e = q_.pop_used();
    any = true;
    complete_used(e);
  }
  return any;
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool blk_device<T, Dma, QueueDepth, Watch>::check_device() noexcept {
  if (!running_ || !(t_->status() & status::needs_reset))
    return false;
  ++stats_.needs_reset;
  stop(io::error::io_failure);
  return true;
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void blk_device<T, Dma, QueueDepth, Watch>::shutdown() noexcept {
  if (t_ == nullptr)
    return;
  stop(io::error::closed);
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<void, blk_init_error>
blk_device<T, Dma, QueueDepth, Watch>::read_geometry(const blk_config& cfg) noexcept {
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

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
io::result<bool> blk_device<T, Dma, QueueDepth, Watch>::submit(slot& s, const params& p) noexcept {
  s.payload.k = p.k;
  if (!running_)
    return std::unexpected(io::error::closed);
  if (p.k == kind::flush) {
    ++stats_.flushes;
    if constexpr (Watch::account_type::counts_writes)
      if (watch_.account.tell_loss())
        return std::unexpected(io::error::io_failure);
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
    const auto dir = p.k == kind::read ? machine::dma_read_direction(s.buffer)
                                       : machine::dma_direction::to_device;
    // The device sees the spare region (read) or the active region (write): map the
    // lease as it is, then offset into it.
    const auto a = dma_->map(s.buffer, dir);
    if (!a) {
      ++stats_.dma_map_failures;
      return std::unexpected(io::error::no_buffer_space);
    }
    s.payload.mapped = true;
    const std::byte* start = p.k == kind::read ? s.buffer.spare().data() : s.buffer.bytes().data();
    data_dma_ = dma_addr{a->value +
                         static_cast<std::uint64_t>(start - machine::dma_range(s.buffer).data())};
    ++(p.k == kind::read ? stats_.reads : stats_.writes);
  }
  const std::uint16_t t = free_[--free_count_];
  s.payload.triple = t;
  owner_[t] = table_.id_of(s);
  in_use_[t] = true;
  if constexpr (Watch::watches)
    watch_.submitted(t, free_count_ + 1 == triples_);
  post(t,
       p.k == kind::flush  ? blk_req::flush
       : p.k == kind::read ? blk_req::in
                           : blk_req::out,
       p.lba << sector_shift_, s.payload.bytes, p.k == kind::read);
  return false;
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void blk_device<T, Dma, QueueDepth, Watch>::post(std::uint16_t t, std::uint32_t type,
                                                 std::uint64_t sector, std::uint32_t bytes,
                                                 bool device_writes) noexcept {
  if constexpr (Watch::account_type::counts_writes)
    if (type == blk_req::flush)
      watch_.account.flush_sent(t);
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

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void blk_device<T, Dma, QueueDepth, Watch>::count_answer(
    [[maybe_unused]] std::uint16_t triple, [[maybe_unused]] const payload& asked,
    [[maybe_unused]] std::int64_t result) noexcept {
  if constexpr (Watch::account_type::counts_writes) {
    if (result < 0 || !g_.volatile_cache)
      return;
    if (asked.k == kind::flush || asked.flushing)
      watch_.account.flush_done(triple);
    else if (asked.k == kind::write)
      watch_.account.write_done();
  }
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void blk_device<T, Dma, QueueDepth, Watch>::complete_used(const used_elem& e) noexcept {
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
  const auto st =
      std::to_integer<std::uint8_t>(*reinterpret_cast<volatile const std::byte*>(record(t) + 16));
  payload& p = s->payload;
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
  count_answer(t, p, result);
  if (p.mapped) {
    dma_->unmap(s->buffer, p.k == kind::read ? machine::dma_read_direction(s->buffer)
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

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void blk_device<T, Dma, QueueDepth, Watch>::stop(io::error e) noexcept {
  if (!stop_device(*t_))
    panic("virtio-blk: the device did not reset; its buffers cannot be released");
  running_ = false;
  if constexpr (Watch::account_type::counts_writes)
    watch_.account.switched_off(e != io::error::closed);
  // First everything is given up, then who waits is told: a program that is resumed may call
  // init, and its new requests take the tags again.
  io::op_id stopped[QueueDepth]{};
  std::size_t count = 0;
  for (std::uint16_t t = 0; t < triples_; ++t) {
    if (!in_use_[t])
      continue;
    in_use_[t] = false;
    slot* s = table_.lookup(owner_[t]);
    if (s == nullptr)
      continue;
    if (s->payload.mapped) {
      dma_->unmap(s->buffer, s->payload.k == kind::read ? machine::dma_read_direction(s->buffer)
                                                        : machine::dma_direction::to_device);
      s->payload.mapped = false;
    }
    stopped[count++] = owner_[t];
  }
  free_count_ = 0;
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
  t_ = nullptr;
  for (std::size_t i = 0; i < count; ++i)
    if (auto h = table_.complete(stopped[i], err(e)))
      h.resume();
}

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::unexpected<blk_init_error>
blk_device<T, Dma, QueueDepth, Watch>::fail(blk_init_error e) noexcept {
  if (!stop_device(*t_))
    panic("virtio-blk: the device did not reset");
  t_->set_status(status::failed);
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
  t_ = nullptr;
  return std::unexpected(e);
}

} // namespace vtr::virtio
