// The bodies of virtio::net_device's and net_queue's member functions (vtr/virtio/net.hpp,
// which declares them with their contracts). Part of net.hpp, which includes it at its
// end; included first, it includes net.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/virtio/net.hpp> // IWYU pragma: keep

namespace vtr::virtio {

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::expected<void, init_error>
net_device<T, Dma, MaxPairs>::init(T& t, Dma& dma, std::span<std::byte> mem, buffer_pool& rx_pool,
                                   const net_config& cfg) noexcept {
  if (!t.reset())
    return std::unexpected(init_error::reset_timeout); // nothing posted yet
  t_ = &t;
  dma_ = &dma;
  t.set_status(status::acknowledge);
  t.set_status(status::acknowledge | status::driver);
  const std::uint64_t offered = t.device_features();
  if (!(offered & feature::version_1))
    return fail(init_error::no_version_1);
  std::uint64_t wanted = feature::version_1 | feature::net_mac | feature::net_status;
  if (cfg.event_idx)
    wanted |= feature::ring_event_idx;
  if (cfg.checksum_offload)
    wanted |= feature::net_csum | feature::net_guest_csum;
  if (cfg.mergeable_rx)
    wanted |= feature::net_mrg_rxbuf;
  if (cfg.indirect_desc)
    wanted |= feature::indirect_desc;
  // Segmentation needs the device to checksum (5.1.3.1), and both families: the stack
  // asks for it per frame without knowing which one a device would take.
  constexpr std::uint64_t tso = feature::net_host_tso4 | feature::net_host_tso6;
  if (cfg.segmentation_offload && cfg.checksum_offload && (offered & tso) == tso &&
      (offered & feature::net_csum))
    wanted |= tso;
  // The device's pairs, and where the control queue is (after its last pair).
  // max_virtqueue_pairs is read before FEATURES_OK (3.1.1 step 4 allows reading the
  // configuration then): a count outside 1..0x7fff is not taken, and the device is
  // driven as one without MQ. 0 and anything past 0x8000 break 5.1.4.2; 0x8000 is allowed
  // there, but its control queue (2 * 0x8000) has no 16-bit queue index (review P9D-2).
  std::uint16_t device_pairs = 1;
  if constexpr (multi)
    if ((offered & net_feature::ctrl_vq) && (offered & net_feature::mq) && cfg.max_pairs != 1) {
      const std::uint16_t dp = t.config16(net_config_max_pairs);
      if (dp >= 1 && dp <= max_control_pairs) {
        wanted |= net_feature::ctrl_vq | net_feature::mq;
        device_pairs = dp;
      }
    }
  features_ = offered & wanted;
  t.set_driver_features(features_);
  t.set_status(status::acknowledge | status::driver | status::features_ok);
  if (!(t.status() & status::features_ok))
    return fail(init_error::features_rejected);

  // The pairs used: the device's, at most MaxPairs and cfg.max_pairs.
  pairs_ = device_pairs < MaxPairs ? device_pairs : static_cast<std::uint16_t>(MaxPairs);
  if (cfg.max_pairs != 0 && cfg.max_pairs < pairs_)
    pairs_ = cfg.max_pairs;

  // A power of two (4.1.4.3.2), at most what every queue allows.
  std::uint16_t n = std::bit_floor(cfg.queue_size > max_queue ? max_queue : cfg.queue_size);
  for (std::uint16_t q = 0; q < 2 * pairs_; ++q) {
    const std::uint16_t m = t.queue_max(q);
    if (m == 0)
      return fail(init_error::queue_unavailable);
    while (n > m)
      n = static_cast<std::uint16_t>(n / 2);
  }
  if (n < 2 || mem.size() < memory_needed(n))
    return fail(init_error::no_memory);
  if (const auto a = dma.map_static(mem)) {
    mem_ = mem;
    mem_dma_ = *a;
  } else
    return fail(init_error::no_memory); // the device cannot reach it
  // A chain head is slot << shift: one descriptor per receive buffer with MRG_RXBUF, one
  // ring slot per transmit chain with INDIRECT_DESC, else two.
  rx_shift_ = (features_ & feature::net_mrg_rxbuf) ? 0 : 1;
  tx_shift_ = (features_ & feature::indirect_desc) ? 0 : 1;
  rx_slots_ = static_cast<std::uint16_t>(n >> rx_shift_);
  tx_slots_ = static_cast<std::uint16_t>(n >> tx_shift_);
  const std::size_t qbytes = split_queue::bytes_needed(n);
  const std::size_t pbytes = pair_memory(n);
  for (std::uint16_t i = 0; i < pairs_; ++i) {
    net_queue& p = q_[i];
    auto m = mem.subspan(i * pbytes, pbytes);
    p.rx_.init(m.subspan(0, qbytes), n);
    p.tx_.init(m.subspan(qbytes, qbytes), n);
    p.rx_.use_event_idx(features_ & feature::ring_event_idx);
    p.tx_.use_event_idx(features_ & feature::ring_event_idx);
    p.rx_.set_interrupts(true);
    // Receive headers (n / 2), then transmit records (n), 16-byte aligned.
    p.hdrs_ = m.data() + 2 * qbytes;
    p.tx_records_ = p.hdrs_ + (std::size_t{n} / 2) * rx_hdr_bytes;
    std::memset(p.hdrs_, 0, pbytes - 2 * qbytes);
    p.tx_.set_interrupts(cfg.tx_vector != no_vector);
    const auto vec = [&](std::uint16_t base) {
      return base == no_vector ? no_vector : static_cast<std::uint16_t>(base + i);
    };
    if (!setup(t, static_cast<std::uint16_t>(2 * i), p.rx_, vec(cfg.rx_vector)) ||
        !setup(t, static_cast<std::uint16_t>(2 * i + 1), p.tx_, vec(cfg.tx_vector)))
      return fail(init_error::vector_rejected);
  }
  if constexpr (multi)
    if (features_ & net_feature::mq) {
      ctl_.index = static_cast<std::uint16_t>(2 * device_pairs);
      if (t.queue_max(ctl_.index) < control_size)
        return fail(init_error::queue_unavailable);
      const std::size_t cbytes = split_queue::bytes_needed(control_size);
      ctl_.queue.init(mem.subspan(MaxPairs * pbytes, cbytes), control_size);
      ctl_.queue.set_interrupts(false);
      ctl_.command = mem.data() + MaxPairs * pbytes + cbytes;
      if (!setup(t, ctl_.index, ctl_.queue, no_vector))
        return fail(init_error::vector_rejected);
    }
  if (!t.set_config_vector((features_ & feature::net_status) ? cfg.config_vector : no_vector))
    return fail(init_error::vector_rejected);

  if (features_ & feature::net_mac) {
    // Six fields, read until the configuration generation is the same before and after
    // (2.5.1), so a change in between is not half seen. Bounded: a device whose
    // generation never settles fails initialization rather than hang it.
    bool stable = false;
    for (unsigned attempt = 0; attempt < config_read_attempts && !stable; ++attempt) {
      const std::uint8_t before = t.config_generation();
      for (std::uint16_t i = 0; i < 6; ++i)
        mac_.bytes[i] = t.config8(i);
      stable = t.config_generation() == before;
    }
    if (!stable)
      return fail(init_error::config_unstable);
  } else
    mac_ = {{0x02, 0x76, 0x74, 0x72, 0x00, 0x00}};

  for (std::uint16_t i = 0; i < pairs_; ++i) {
    net_queue& p = q_[i];
    p.tx_free_count_ = 0;
    for (std::uint16_t s = 0; s < tx_slots_; ++s)
      p.tx_free_[p.tx_free_count_++] = s;
  }
  if (!q_[0].post_all(rx_pool))
    return fail(init_error::no_buffers);
  t.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
  ready_ = true;
  failed_ = false;
  q_[0].kick(q_[0].rx_, 0);
  link_up_ = read_link();
  if constexpr (multi)
    if (pairs_ > 1) {
      const auto r = set_pairs(pairs_);
      if (!r)
        return fail(r.error());
      if (!*r) { // refused: the device stays at one pair (5.1.6.5.5)
        ++q_[0].stats_.control_rejected;
        pairs_ = 1;
      }
    }
  return {};
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::optional<bool> net_device<T, Dma, MaxPairs>::link_changed() noexcept {
  if (!ready())
    return std::nullopt;
  if (t_->status() & status::needs_reset) {
    ++q_[0].stats_.needs_reset;
    if constexpr (multi) {
      reset_or_panic();
      stopped_.store(true, std::memory_order_release);
      q_[0].release_all();
    } else {
      shutdown();
      failed_ = true;
    }
    if (!std::exchange(link_up_, false))
      return std::nullopt;
    ++q_[0].stats_.link_changes;
    return false;
  }
  const bool up = read_link();
  if (up == link_up_)
    return std::nullopt;
  link_up_ = up;
  ++q_[0].stats_.link_changes;
  return up;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::shutdown() noexcept {
  if (!t_)
    return;
  reset_or_panic();
  release_all();
  ready_ = false;
  t_ = nullptr;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline io::packet_capabilities net_device<T, Dma, MaxPairs>::capabilities() const noexcept {
  io::packet_capabilities c;
  c.tx_checksum_offload = (features_ & feature::net_csum) != 0;
  if (features_ & feature::net_host_tso4)
    c.tso_max_frame = max_segmented_frame;
  return c;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::expected<void, init_error>
net_device<T, Dma, MaxPairs>::net_queue::start(buffer_pool& pool) noexcept {
  const auto i = index();
  if (!d_->ready() || i >= d_->pairs_ || started_)
    return std::unexpected(init_error::bad_queue);
  if (!post_all(pool))
    return std::unexpected(init_error::no_buffers);
  kick(rx_, static_cast<std::uint16_t>(2 * i));
  return {};
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline io::outcome<void>
net_device<T, Dma, MaxPairs>::net_queue::try_transmit_segmented(vtr::lease l,
                                                                std::uint32_t segment_size) {
  if (segment_size == 0 || segment_size > 0xffff)
    io::raise_packet_failure(io::error::invalid_argument);
  return transmit(std::move(l), segment_size);
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline io::outcome<void>
net_device<T, Dma, MaxPairs>::net_queue::transmit(vtr::lease l, std::uint32_t segment_size) {
  if (!live()) // stopped, or a pair not started (5.1.6.5.5: none past the pair count)
    io::raise_packet_failure(d_->stop_code());
  reclaim_tx();
  std::byte gso[net_hdr_size];
  if (segment_size ? l.size() > max_segmented_frame || !gso_header(gso, l.bytes(), segment_size)
                   : !io::frame_fits(capabilities().mtu, l.bytes()))
    io::raise_packet_failure(io::error::invalid_argument);
  if (tx_free_count_ == 0) {
    ++stats_.tx_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  const auto mapped = d_->dma_->map(l, machine::dma_direction::to_device);
  if (!mapped) { // the domain has no mapping for it now: as a full ring
    ++stats_.dma_map_failures;
    return std::unexpected(io::error::no_buffer_space);
  }
  const std::uint16_t s = tx_free_[--tx_free_count_];
  // Slot s's record: a two-entry indirect table, then the header.
  std::byte* rec = tx_records_ + std::size_t{s} * tx_record_bytes;
  std::byte* hdr = rec + 2 * sizeof(desc);
  if (segment_size != 0) {
    std::memcpy(hdr, gso, net_hdr_size);
    ++stats_.tx_segmented;
  } else {
    fill_tx_header(hdr, l);
  }
  // The chain: header, then frame; in the record's table with INDIRECT_DESC (one ring
  // slot), else in the ring itself (two).
  const desc chain[2] = {
      {d_->static_dma(hdr).value, net_hdr_size, desc_next, 1},
      {mapped->value, l.size(), 0, 0},
  };
  const auto head = static_cast<std::uint16_t>(s << d_->tx_shift_);
  if (d_->tx_shift_ == 0) {
    std::memcpy(rec, chain, sizeof chain);
    tx_.descriptor(head) = {d_->static_dma(rec).value, sizeof chain, desc_indirect, 0};
  } else {
    tx_.descriptor(head) = chain[0];
    tx_.descriptor(head).next = static_cast<std::uint16_t>(head + 1);
    tx_.descriptor(static_cast<std::uint16_t>(head + 1)) = chain[1];
  }
  tx_lease_[s] = std::move(l);
  tx_.publish(head);
  kick(tx_, static_cast<std::uint16_t>(2 * index() + 1));
  ++stats_.tx_frames;
  return {};
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::poll() noexcept {
  if constexpr (multi)
    if (started_ && d_->stopped()) // reset by core 0: this core releases its buffers
      release_all();
  const bool ready = live(); // after shutdown, or before start, the rings are not ours
  bool progress = ready && reclaim_tx();
  if (ready && parked_count_ > 0 && repost_parked())
    progress = true;
  if (waiter_ && (waiter_->canceled_ || !ready || rx_.has_used())) {
    receive_awaiter* w = std::exchange(waiter_, nullptr);
    w->reg_.unregister();
    if (!w->canceled_ && ready)
      w->result_ = take_rx(std::move(w->l_));
    else if (!w->canceled_) // stopped: the awaiter raises the code, its lease released
      w->result_ = {std::unexpected(d_->stop_code()), std::move(w->l_)};
    w->done_ = true;
    w->h_.resume();
    progress = true;
  }
  return progress;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::receive_awaiter::await_ready() noexcept {
  if (t_.requested()) {
    canceled_ = true;
    return true;
  }
  if (!q_->live())
    return true;
  if (q_->waiter_ == nullptr && q_->rx_.has_used()) {
    result_ = q_->take_rx(std::move(l_));
    done_ = true;
    return true;
  }
  return false;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::receive_awaiter::await_suspend(
    std::coroutine_handle<> h) noexcept {
  h_ = h;
  q_->waiter_ = this; // one receive at a time
  reg_.self = this;
  t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
    // Completed at the next poll(); cancellation callbacks never resume.
    static_cast<hook*>(r)->self->canceled_ = true;
  });
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline io::completion<std::size_t>
net_device<T, Dma, MaxPairs>::net_queue::receive_awaiter::await_resume() {
  if (done_ && !canceled_)
    return io::packet_received(std::move(result_));
  return io::packet_received(
      {std::unexpected(canceled_ ? io::error::canceled : q_->d_->stop_code()), std::move(l_)});
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::post_all(buffer_pool& pool) noexcept {
  for (std::uint16_t s = 0; s < d_->rx_slots_; ++s) {
    vtr::lease l = pool.try_acquire();
    if (l.empty() || l.capacity() < d_->rx_buffer_bytes())
      return false;
    post_rx(s, std::move(l));
  }
  started_ = true;
  return true;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::kick(split_queue& vq,
                                                          std::uint16_t q) noexcept {
  if (vq.needs_notify()) {
    d_->t_->notify(q);
    ++stats_.notifications;
  }
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::post_rx(std::uint16_t s,
                                                             vtr::lease l) noexcept {
  l.clear();
  const auto mapped = d_->dma_->map(l, machine::dma_direction::from_device);
  if (!mapped) {
    ++stats_.dma_map_failures;
    parked_[s] = std::move(l);
    ++parked_count_;
    return false;
  }
  const auto head = static_cast<std::uint16_t>(s << d_->rx_shift_);
  if (d_->rx_shift_ == 0) { // MRG_RXBUF: the header goes at the start of the buffer
    rx_.descriptor(head) = {mapped->value, l.tailroom(), desc_write, 0};
  } else {
    std::byte* hdr = hdrs_ + std::size_t{s} * rx_hdr_bytes;
    rx_.descriptor(head) = {d_->static_dma(hdr).value, net_hdr_size,
                            static_cast<std::uint16_t>(desc_next | desc_write),
                            static_cast<std::uint16_t>(head + 1)};
    rx_.descriptor(static_cast<std::uint16_t>(head + 1)) = {mapped->value, l.tailroom(), desc_write,
                                                            0};
  }
  rx_lease_[s] = std::move(l);
  rx_.publish(head);
  return true;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::repost_parked() noexcept {
  bool posted = false;
  for (std::uint16_t s = 0; s < d_->rx_slots_ && parked_count_ > 0; ++s) {
    if (parked_[s].empty())
      continue;
    --parked_count_;
    if (post_rx(s, std::move(parked_[s])))
      posted = true;
    else
      break; // still refused: the rest wait for the next poll
  }
  if (posted)
    kick(rx_, static_cast<std::uint16_t>(2 * index()));
  return posted;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline int
net_device<T, Dma, MaxPairs>::net_queue::slot_of(const used_elem& e, const vtr::lease* leases,
                                                 unsigned shift, std::uint16_t slots) noexcept {
  const std::uint32_t s = e.id >> shift;
  if ((e.id & ((1u << shift) - 1)) || s >= slots || leases[s].empty()) {
    ++stats_.bad_used;
    return -1;
  }
  return static_cast<int>(s);
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::release_all() noexcept {
  for (std::uint16_t s = 0; s < max_queue; ++s) {
    d_->release(rx_lease_[s], machine::dma_direction::from_device);
    d_->release(tx_lease_[s], machine::dma_direction::to_device);
    parked_[s].reset(); // never mapped
  }
  parked_count_ = 0;
  started_ = false;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::fill_tx_header(std::byte* hdr,
                                                                    const vtr::lease& l) noexcept {
  std::memset(hdr, 0, net_hdr_size);
  if (d_->features_ & feature::net_csum)
    mark_checksum(hdr, l.bytes());
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool
net_device<T, Dma, MaxPairs>::net_queue::gso_header(std::byte* hdr, std::span<const std::byte> f,
                                                    std::uint32_t segment_size) const noexcept {
  if (!(d_->features_ & feature::net_host_tso4) || f.size() < 14 + 20)
    return false;
  std::size_t ip_len;
  std::uint8_t type;
  if (f[12] == std::byte{0x08} && f[13] == std::byte{0x00}) {
    const auto vihl = std::to_integer<std::uint8_t>(f[14]);
    ip_len = std::size_t{vihl & 0xfu} * 4;
    if ((vihl >> 4) != 4 || ip_len < 20 || f[23] != std::byte{6} ||
        (std::to_integer<std::uint8_t>(f[20]) & 0x3f) || f[21] != std::byte{0})
      return false;
    type = net_hdr::gso_tcpv4;
  } else if (f[12] == std::byte{0x86} && f[13] == std::byte{0xdd}) {
    if ((std::to_integer<std::uint8_t>(f[14]) >> 4) != 6 || f[20] != std::byte{6})
      return false; // not TCP right after the fixed header
    ip_len = 40;
    type = net_hdr::gso_tcpv6;
  } else {
    return false;
  }
  const std::size_t tcp = 14 + ip_len;
  if (f.size() < tcp + 20)
    return false;
  const std::size_t headers =
      tcp + std::size_t{std::to_integer<std::uint8_t>(f[tcp + 12])} / 16 * 4;
  if (headers < tcp + 20 || f.size() <= headers ||
      (std::to_integer<std::uint8_t>(f[tcp + 13]) & 0x80)) // CWR
    return false;
  std::memset(hdr, 0, net_hdr_size);
  hdr[net_hdr::flags] = std::byte{net_hdr::needs_csum};
  hdr[net_hdr::gso_type] = std::byte{type};
  const auto hl = static_cast<std::uint16_t>(headers);
  const auto gs = static_cast<std::uint16_t>(segment_size);
  const auto start = static_cast<std::uint16_t>(tcp);
  const std::uint16_t off = 16;
  std::memcpy(hdr + net_hdr::hdr_len, &hl, 2); // little-endian (checked in virtqueue)
  std::memcpy(hdr + net_hdr::gso_size, &gs, 2);
  std::memcpy(hdr + net_hdr::csum_start, &start, 2);
  std::memcpy(hdr + net_hdr::csum_offset, &off, 2);
  return true;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void
net_device<T, Dma, MaxPairs>::net_queue::mark_checksum(std::byte* hdr,
                                                       std::span<const std::byte> f) noexcept {
  if (f.size() < 34 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00})
    return;
  const auto vihl = std::to_integer<std::uint8_t>(f[14]);
  const std::size_t ihl = std::size_t{vihl & 0xfu} * 4;
  if ((vihl >> 4) != 4 || ihl < 20 || f.size() < 14 + ihl + 8)
    return;
  if ((std::to_integer<std::uint8_t>(f[20]) & 0x3f) || f[21] != std::byte{0}) // MF/offset
    return;
  const auto proto = std::to_integer<std::uint8_t>(f[23]);
  std::uint16_t off;
  if (proto == 6)
    off = 16;
  else if (proto == 17)
    off = 6;
  else
    return;
  const auto start = static_cast<std::uint16_t>(14 + ihl);
  hdr[net_hdr::flags] = std::byte{net_hdr::needs_csum};
  std::memcpy(hdr + net_hdr::csum_start, &start, 2); // little-endian (checked in virtqueue)
  std::memcpy(hdr + net_hdr::csum_offset, &off, 2);
  ++stats_.tx_csum_offloaded;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::net_queue::reclaim_tx() noexcept {
  bool any = false;
  while (tx_.has_used()) {
    const int s = slot_of(tx_.pop_used(), tx_lease_, d_->tx_shift_, d_->tx_slots_);
    if (s < 0)
      continue;
    d_->release(tx_lease_[s], machine::dma_direction::to_device);
    tx_free_[tx_free_count_++] = static_cast<std::uint16_t>(s);
    any = true;
  }
  return any;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::note_rx_flags(std::byte flags) noexcept {
  last_rx_csum_ok_ = false;
  if (!(d_->features_ & feature::net_guest_csum))
    return;
  const auto fl = std::to_integer<std::uint8_t>(flags);
  if (fl & net_hdr::data_valid) {
    last_rx_csum_ok_ = true;
    ++stats_.rx_csum_valid;
  } else if (fl & net_hdr::needs_csum) {
    last_rx_csum_ok_ = true;
    ++stats_.rx_csum_partial;
  }
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline vtr::lease net_device<T, Dma, MaxPairs>::net_queue::unpost_rx(std::uint16_t s) noexcept {
  vtr::lease l = std::move(rx_lease_[s]);
  d_->dma_->unmap(l, machine::dma_direction::from_device);
  return l;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::repost_used(std::uint16_t n) noexcept {
  for (; n > 0; --n) {
    const int s = rx_slot_of(rx_.pop_used());
    if (s >= 0)
      post_rx(static_cast<std::uint16_t>(s), unpost_rx(static_cast<std::uint16_t>(s)));
  }
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::net_queue::discard_returned() noexcept {
  const std::uint16_t n = rx_.used_count();
  stats_.rx_discarded += n;
  repost_used(n);
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline io::completion<std::size_t>
net_device<T, Dma, MaxPairs>::net_queue::take_rx(vtr::lease fresh) noexcept {
  const auto rxq = static_cast<std::uint16_t>(2 * index());
  const bool mergeable = d_->rx_shift_ == 0;
  for (;;) {
    if (!rx_.has_used())
      return {std::unexpected(io::error::io_failure), std::move(fresh)};
    const used_elem e = rx_.pop_used();
    const int si = rx_slot_of(e);
    if (si < 0) {
      if (mergeable)
        discard_returned();
      continue;
    }
    const auto s = static_cast<std::uint16_t>(si);
    vtr::lease filled = unpost_rx(s); // posted cleared: the whole capacity is spare
    // With MRG_RXBUF the header leads the buffer and the frame follows it; without, the
    // header is in its own descriptor and the buffer holds the frame alone.
    const std::uint32_t start = mergeable ? net_hdr_size : 0;
    const std::byte* hdr = mergeable ? filled.storage() : hdrs_ + std::size_t{s} * rx_hdr_bytes;
    if (e.len < net_hdr_size || e.len - net_hdr_size > filled.tailroom() - start) {
      ++stats_.rx_short; // no header, or more than the buffer holds: never read past it
      post_rx(s, std::move(filled));
      if (mergeable)
        discard_returned();
      kick(rx_, rxq);
      continue;
    }
    const std::uint32_t len = e.len - net_hdr_size;
    if (mergeable) {
      std::uint16_t buffers = 0;
      std::memcpy(&buffers, hdr + net_hdr::num_buffers, 2); // little-endian
      if (buffers != 1) {
        auto r = take_merged(e, s, std::move(filled), buffers, fresh);
        kick(rx_, rxq);
        if (r)
          return std::move(*r);
        continue;
      }
    }
    if (len == 0) {
      ++stats_.rx_short;
      post_rx(s, std::move(filled));
      kick(rx_, rxq);
      continue;
    }
    filled.set_region(start, len); // the frame alone: the header is stripped
    ++stats_.rx_frames;
    note_rx_flags(hdr[net_hdr::flags]);
    if (fresh.capacity() >= d_->rx_buffer_bytes()) {
      post_rx(s, std::move(fresh));
      kick(rx_, rxq);
      return {len, std::move(filled)};
    }
    // Too small to post: copy into the caller's buffer and repost ours. A frame that
    // does not fit is dropped and reported, never cut short and passed on as whole.
    if (len > fresh.tailroom()) {
      ++stats_.rx_too_long;
      post_rx(s, std::move(filled));
      kick(rx_, rxq);
      return {std::unexpected(io::error::message_too_long), std::move(fresh)};
    }
    ++stats_.rx_copied;
    std::memcpy(fresh.append(len).data(), filled.bytes().data(), len);
    post_rx(s, std::move(filled));
    kick(rx_, rxq);
    return {len, std::move(fresh)};
  }
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::optional<io::completion<std::size_t>>
net_device<T, Dma, MaxPairs>::net_queue::take_merged(const used_elem& e, std::uint16_t s,
                                                     vtr::lease first, std::uint16_t buffers,
                                                     vtr::lease& fresh) noexcept {
  const std::uint16_t returned = rx_.used_count();
  if (buffers == 0 || buffers - 1 > returned) { // (int arithmetic)
    ++stats_.bad_used;
    post_rx(s, std::move(first));
    // More than returned: the packet claims every entry there is (never read past it).
    if (buffers != 0)
      repost_used(returned);
    return std::nullopt;
  }
  const std::uint32_t base = fresh.size();
  const std::byte flags = first.storage()[net_hdr::flags];
  bool fits = true, valid = true;
  const auto gather = [&](const std::byte* p, std::uint32_t n) noexcept {
    if (!fits || !valid)
      return;
    if (n > fresh.tailroom()) {
      fits = false;
      return;
    }
    std::memcpy(fresh.append(n).data(), p, n);
  };
  gather(first.storage() + net_hdr_size, e.len - net_hdr_size);
  post_rx(s, std::move(first));
  for (std::uint16_t i = 1; i < buffers; ++i) {
    const used_elem part = rx_.pop_used();
    const int ps = rx_slot_of(part);
    if (ps < 0) {
      valid = false; // counted (bad_used); the remaining parts are still reposted
      continue;
    }
    vtr::lease b = unpost_rx(static_cast<std::uint16_t>(ps));
    if (part.len > b.tailroom()) {
      ++stats_.rx_short;
      valid = false;
    } else {
      gather(b.storage(), part.len);
    }
    post_rx(static_cast<std::uint16_t>(ps), std::move(b));
  }
  const std::uint32_t total = fresh.size() - base;
  if (!valid || (fits && total == 0)) {
    if (valid)
      ++stats_.rx_short;
    fresh.set_region(fresh.offset(), base);
    return std::nullopt;
  }
  if (!fits) { // a frame that does not fit is dropped and reported, never cut short
    ++stats_.rx_too_long;
    fresh.set_region(fresh.offset(), base);
    return io::completion<std::size_t>{std::unexpected(io::error::message_too_long),
                                       std::move(fresh)};
  }
  ++stats_.rx_frames;
  ++stats_.rx_merged;
  note_rx_flags(flags);
  return io::completion<std::size_t>{std::size_t{total}, std::move(fresh)};
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::unexpected<init_error> net_device<T, Dma, MaxPairs>::fail(init_error e) noexcept {
  reset_or_panic(); // stop any DMA before buffers are released
  t_->set_status(status::failed);
  release_all();
  ready_ = false;
  t_ = nullptr;
  return std::unexpected(e);
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::release(vtr::lease& l,
                                                  machine::dma_direction dir) noexcept {
  if (l.empty())
    return;
  dma_->unmap(l, dir);
  l.reset();
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline void net_device<T, Dma, MaxPairs>::release_all() noexcept {
  for (unsigned i = 0; i < MaxPairs; ++i)
    q_[i].release_all();
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::setup(T& t, std::uint16_t q, split_queue& vq,
                                                std::uint16_t vector) noexcept {
  const bool ok = t.setup_queue(q, vq.size(), static_dma(vq.desc_area()),
                                static_dma(vq.avail_area()), static_dma(vq.used_area()), vector);
  t.enable_queue(q);
  return ok;
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::read_link() const noexcept {
  if (!(features_ & feature::net_status))
    return true;
  return (t_->config16(6) & net_s_link_up) != 0; // le16 status after the MAC
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline std::expected<bool, init_error>
net_device<T, Dma, MaxPairs>::set_pairs(std::uint16_t n) noexcept
  requires(multi)
{
  std::byte* c = ctl_.command; // class, command | pairs (le16) | ack
  c[0] = std::byte{net_ctrl_mq};
  c[1] = std::byte{net_ctrl_mq_vq_pairs_set};
  std::memcpy(c + 2, &n, 2); // little-endian (checked in virtqueue)
  c[4] = std::byte{0xff};
  split_queue& q = ctl_.queue;
  q.descriptor(0) = {static_dma(c).value, 2, desc_next, 1};
  q.descriptor(1) = {static_dma(c + 2).value, 2, desc_next, 2};
  q.descriptor(2) = {static_dma(c + 4).value, 1, desc_write, 0};
  q.publish(0);
  t_->notify(ctl_.index);
  for (unsigned i = 0; i < control_poll_attempts; ++i)
    if (q.has_used()) {
      (void)q.pop_used();
      return std::to_integer<std::uint8_t>(*static_cast<volatile std::byte*>(c + 4)) == net_ok;
    }
  return std::unexpected(init_error::control_timeout);
}

template <transport T, machine::dma_domain Dma, unsigned MaxPairs>
inline bool net_device<T, Dma, MaxPairs>::stopped() const noexcept {
  if constexpr (multi)
    return stopped_.load(std::memory_order_acquire);
  else
    return false;
}

} // namespace vtr::virtio
