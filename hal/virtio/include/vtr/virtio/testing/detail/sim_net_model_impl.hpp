// The bodies of sim_net_model.hpp's functions. Their declarations and contracts are in
// `../sim_net_model.hpp`, which includes this file at its end; included first, it includes
// sim_net_model.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/virtio/testing/sim_net_model.hpp> // IWYU pragma: keep

namespace vtr::virtio::testing {

inline sim_net_model::sim_net_model(options chosen) : o_(chosen) {
  if (o_.pairs > 1)
    o_.features |= (1ull << 17) | (1ull << 22); // CTRL_VQ, MQ
}

inline bool sim_net_model::reset() noexcept {
  ++resets;
  if (o_.never_resets || stuck_reset || gone)
    return false; // status never reads back 0; the device keeps its rings
  status_ = 0;
  for (auto& q : q_)
    q = {};
  active_pairs = 1;
  return true;
}

inline void sim_net_model::set_status(std::uint8_t to) noexcept {
  // VIRTIO 1.2 2.1.2: bits are never cleared, and after FAILED only a reset follows;
  // 3.1.1: ACKNOWLEDGE, DRIVER, FEATURES_OK, DRIVER_OK in that order.
  if (status_ & ~to)
    violation("a device status bit was cleared (2.1.2)");
  if (status_ & status::failed)
    violation("device status written after FAILED without a reset (2.1.2)");
  const std::uint8_t added = to & ~status_;
  if (((added & status::driver) && !(to & status::acknowledge)) ||
      ((added & status::features_ok) && !(to & status::driver)) ||
      ((added & status::driver_ok) && !(to & status::features_ok)))
    violation("device status bits set out of order (3.1.1)");
  if ((to & status::features_ok) && !(status_ & status::features_ok)) {
    // Accept only a subset of what was offered, with VERSION_1.
    if (o_.reject_features || (driver_features & ~o_.features) ||
        !(driver_features & feature::version_1))
      to = static_cast<std::uint8_t>(to & ~status::features_ok);
  }
  status_ = to;
}

inline void sim_net_model::set_driver_features(std::uint64_t accepted) noexcept {
  if (status_ & status::features_ok)
    violation("features written after FEATURES_OK (3.1.1)");
  if (accepted & ~o_.features)
    violation("a feature the device did not offer was accepted (2.2.1)");
  driver_features = accepted;
}

inline std::uint16_t sim_net_model::queue_max(std::uint16_t index) noexcept {
  if (index < 2 * o_.pairs)
    return o_.queue_max;
  return index == control_index() && o_.pairs > 1 ? 64 : 0;
}

inline bool sim_net_model::setup_queue(std::uint16_t index, std::uint16_t size, dma_addr da,
                                       dma_addr aa, dma_addr ua, std::uint16_t vector) noexcept {
  const std::uint64_t d = da.value, a = aa.value, u = ua.value;
  if (index >= queue_count || queue_max(index) == 0) {
    violation("a queue the device does not have was set up (4.1.4.3)");
    return false;
  }
  auto& s = q_[index];
  if (size == 0 || (size & (size - 1)) || size > queue_max(index))
    violation("queue size not a power of two, or over the maximum (4.1.4.3.2)");
  if (d % 16 || a % 2 || u % 4)
    violation("a ring part is misaligned (2.7)");
  if (s.enabled)
    violation("a queue set up while enabled (4.1.4.3.2)");
  s.size = size;
  s.desc = reinterpret_cast<virtio::desc*>(d);
  s.avail = reinterpret_cast<std::uint16_t*>(a);
  s.used = reinterpret_cast<std::uint16_t*>(u);
  s.vector = vector;
  return vector == no_vector || vector < o_.msix_vectors;
}

inline bool sim_net_model::set_config_vector(std::uint16_t vector) noexcept {
  return vector == no_vector || vector < o_.msix_vectors;
}

inline void sim_net_model::notify(std::uint16_t index) noexcept {
  ++notifications;
  if (!(status_ & status::driver_ok))
    violation("a notification before DRIVER_OK (3.1.1)");
#if defined(VTR_BARRIER_TRACE)
  if (!ordering_.ordered()) // decision 0095
    violation("a notification with no dma_wmb or dma_mb since the last one");
#endif
  if (o_.pairs > 1 && index == control_index()) {
    process_control();
    return;
  }
  if (index < 2 * o_.pairs && !(index & 1))
    q_[index].starved = false; // QEMU flushes the frames it held back
  if (index < 2 * o_.pairs && (index & 1) && !hold_tx)
    process_tx(index);
}

inline void sim_net_model::release_tx() {
  hold_tx = false;
  for (std::uint16_t p = 0; p < o_.pairs; ++p)
    process_tx(static_cast<std::uint16_t>(2 * p + 1));
}

inline std::uint8_t sim_net_model::config8(std::uint16_t off) noexcept {
  if (off < 6)
    return mac[off];
  if (off == 8 || off == 9) { // max_virtqueue_pairs (le16)
    const auto p =
        o_.reported_pairs >= 0 ? static_cast<std::uint16_t>(o_.reported_pairs) : o_.pairs;
    return static_cast<std::uint8_t>(off == 8 ? p : p >> 8);
  }
  return off == 6 && link ? 1 : 0; // status: VIRTIO_NET_S_LINK_UP
}

inline std::uint16_t sim_net_model::config16(std::uint16_t off) noexcept {
  return static_cast<std::uint16_t>(config8(off) | config8(static_cast<std::uint16_t>(off + 1))
                                                       << 8);
}

inline std::uint8_t sim_net_model::config_generation() noexcept {
  ++generation_reads;
  if ((o_.config_changes_once && generation_reads == 2) || o_.config_never_settles)
    ++generation_;
  return generation_;
}

inline std::uint8_t sim_net_model::isr() noexcept {
  ++isr_reads;
  return 0;
}

inline bool sim_net_model::deliver(std::span<const std::byte> frame, std::uint16_t pair) {
  if (pair >= active_pairs) {
    ++rx_dropped;
    return false;
  }
  auto& q = q_[2 * pair];
  // A queue found empty stays closed until the driver notifies it, as QEMU's does
  // (virtio_net_has_buffers): buffers posted without a notification are not seen.
  if (!live(q) || q.starved || q.next_avail == avail_idx(q)) {
    q.starved = live(q);
    ++rx_dropped;
    if (event_idx()) // out of buffers: ask to be told when more are posted
      set_avail_event(q, q.next_avail);
    return false;
  }
  // The header (num_buffers = 1 unless merged), then the frame.
  std::byte hdr[12]{};
  hdr[0] = std::byte{rx_flags};
  hdr[10] = std::byte{1};
  if (driver_features & feature::net_mrg_rxbuf)
    return deliver_mergeable(q, hdr, frame);
  const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
  if (!check_chain(q, head))
    return false;
  const std::size_t done = fill(q, head, {hdr, frame}, 0, ~std::size_t{0});
  push_used(q, head, static_cast<std::uint32_t>(done), true);
  if (event_idx())
    set_avail_event(q, static_cast<std::uint16_t>(q.next_avail + q.size)); // no rx kicks
  return true;
}

inline void sim_net_model::inject_used(unsigned qi, std::uint16_t id, std::uint32_t len) noexcept {
  queue& q = q_[qi < 2 ? qi & 1 : qi % queue_count];
  if (!live(q))
    return;
  auto* ring = reinterpret_cast<std::uint32_t*>(q.used + 2);
  const std::uint16_t i = q.used_idx & (q.size - 1);
  ring[2 * i] = id;
  ring[2 * i + 1] = len;
  ++q.used_idx;
  *reinterpret_cast<volatile std::uint16_t*>(q.used + 1) = q.used_idx;
}

inline void sim_net_model::skew_used(unsigned qi, std::uint16_t delta) noexcept {
  queue& q = q_[qi < 2 ? qi & 1 : qi % queue_count];
  if (!live(q))
    return;
  q.used_idx = static_cast<std::uint16_t>(q.used_idx + delta);
  *reinterpret_cast<volatile std::uint16_t*>(q.used + 1) = q.used_idx;
}

inline std::uint16_t sim_net_model::vector_of(std::uint16_t index) const noexcept {
  return q_[index].vector;
}

inline void sim_net_model::segment(const std::byte*, const std::vector<std::byte>&, std::uint16_t) {
  violation("a frame for the device to cut, and this one cuts none (5.1.6.2.1)");
}

inline void sim_net_model::violation(const char* what) {
  if (violations.size() < 16)
    violations.push_back(what);
}

inline bool sim_net_model::live(const queue& q) const noexcept {
  return (status_ & status::driver_ok) && q.enabled && q.size;
}

inline std::uint16_t sim_net_model::avail_idx(const queue& q) noexcept {
  const auto a = *reinterpret_cast<volatile std::uint16_t*>(q.avail + 1);
  // 2.7.13: the available index only moves forward, at most a queue's worth ahead.
  if (static_cast<std::uint16_t>(a - q.next_avail) > q.size)
    violation("the available index moved back, or over a queue ahead (2.7.13)");
  return a;
}

template <class Visit>
bool sim_net_model::walk(const queue& q, std::uint16_t head, Visit&& visit) {
  bool writable = false;
  const auto step = [&](const virtio::desc& d) {
    if (writable && !(d.flags & desc_write))
      violation("a device-readable descriptor after a writable one (2.7.5.1)");
    writable |= (d.flags & desc_write) != 0;
    visit(d);
  };
  std::uint16_t at = head;
  for (std::uint32_t n = 0;; ++n) {
    if (at >= q.size || n >= q.size) {
      violation("a descriptor chain leaves the table, loops or outgrows the queue (2.7.5.1)");
      return false;
    }
    const virtio::desc& here = q.desc[at];
    if (here.flags & desc_indirect) {
      if (!(driver_features & feature::indirect_desc)) {
        violation("an INDIRECT descriptor without VIRTIO_F_INDIRECT_DESC (2.7.5.3)");
        return false;
      }
      if (here.flags & desc_next) {
        violation("an INDIRECT descriptor with NEXT set (2.7.5.3.1)");
        return false;
      }
      if (here.len == 0 || here.len % 16) {
        violation("an indirect table length not a multiple of 16 (2.7.5.3.1)");
        return false;
      }
      const auto* table = reinterpret_cast<const virtio::desc*>(here.addr);
      const std::uint32_t count = here.len / 16;
      std::uint32_t j = 0;
      for (std::uint32_t m = 0;; ++m) {
        if (j >= count || m >= count) {
          violation("an indirect chain leaves its table or loops (2.7.5.3.1)");
          return false;
        }
        const virtio::desc& x = table[j];
        if (x.flags & desc_indirect) {
          violation("a nested INDIRECT descriptor in an indirect table (2.7.5.3.1)");
          return false;
        }
        step(x);
        if (!(x.flags & desc_next))
          return true;
        j = x.next;
      }
    }
    step(here);
    if (!(here.flags & desc_next))
      return true;
    at = here.next;
  }
}

inline bool sim_net_model::check_chain(const queue& q, std::uint16_t head) {
  return walk(q, head, [](const virtio::desc&) {});
}

inline std::size_t sim_net_model::writable_bytes(const queue& q, std::uint16_t head) {
  std::size_t n = 0;
  walk(q, head, [&](const virtio::desc& d) {
    if (d.flags & desc_write)
      n += d.len;
  });
  return n;
}

inline void sim_net_model::packet::copy(std::byte* dst, std::size_t pos,
                                        std::size_t n) const noexcept {
  if (pos < hdr.size()) {
    const std::size_t k = std::min(n, hdr.size() - pos);
    std::memcpy(dst, hdr.data() + pos, k);
    dst += k;
    pos += k;
    n -= k;
  }
  if (n)
    std::memcpy(dst, frame.data() + (pos - hdr.size()), n);
}

inline std::size_t sim_net_model::fill(const queue& q, std::uint16_t head, const packet& p,
                                       std::size_t from, std::size_t limit) {
  std::size_t done = 0;
  walk(q, head, [&](const virtio::desc& d) {
    if (!(d.flags & desc_write))
      return;
    const std::size_t n = std::min({std::size_t{d.len}, p.size() - from - done, limit - done});
    p.copy(reinterpret_cast<std::byte*>(d.addr), from + done, n);
    done += n;
  });
  return done;
}

inline bool sim_net_model::deliver_mergeable(queue& q, std::byte (&hdr)[12],
                                             std::span<const std::byte> frame) {
  const std::size_t limit = rx_buffer_limit ? rx_buffer_limit : ~std::size_t{0};
  const std::uint16_t avail = avail_idx(q);
  std::vector<std::uint16_t>& heads = heads_; // reused: no allocation per frame
  heads.clear();
  std::size_t covered = 0;
  for (std::uint16_t k = q.next_avail; covered < 12 + frame.size(); ++k) {
    if (k == avail) {
      q.starved = true;
      ++rx_dropped;
      if (event_idx())
        set_avail_event(q, q.next_avail);
      return false;
    }
    const std::uint16_t head = q.avail[2 + (k & (q.size - 1))];
    if (!check_chain(q, head))
      return false;
    covered += std::min(writable_bytes(q, head), limit);
    heads.push_back(head);
  }
  const auto count = static_cast<std::uint16_t>(
      force_num_buffers >= 0 ? force_num_buffers : static_cast<int>(heads.size()));
  std::memcpy(hdr + 10, &count, 2);
  const std::uint16_t old = q.used_idx;
  std::size_t off = 0;
  for (const std::uint16_t head : heads) {
    const std::size_t n = fill(q, head, {hdr, frame}, off, limit);
    off += n;
    const bool first = off == n;
    const bool overlong = first && std::exchange(overlong_first_len, false);
    const bool bad_id = first && std::exchange(bad_first_id, false);
    write_used(q, bad_id ? std::uint16_t{0xfffe} : head,
               overlong ? 0x10000u : static_cast<std::uint32_t>(n));
  }
  q.next_avail = static_cast<std::uint16_t>(q.next_avail + heads.size());
  publish_used(q, old, true);
  if (event_idx())
    set_avail_event(q, static_cast<std::uint16_t>(q.next_avail + q.size)); // no rx kicks
  return true;
}

inline void sim_net_model::set_avail_event(queue& q, std::uint16_t v) noexcept {
  *reinterpret_cast<volatile std::uint16_t*>(q.used + 2 + 4 * std::size_t{q.size}) = v;
}

inline void sim_net_model::push_used(queue& q, std::uint16_t id, std::uint32_t len,
                                     bool count_interrupt) {
  const std::uint16_t old = q.used_idx;
  write_used(q, id, len);
  publish_used(q, old, count_interrupt);
}

inline void sim_net_model::write_used(queue& q, std::uint16_t id, std::uint32_t len) {
  auto* ring = reinterpret_cast<std::uint32_t*>(q.used + 2);
  const std::uint16_t i = q.used_idx & (q.size - 1);
  ring[2 * i] = o_.corrupt_used_ids ? 0xfffe : id;
  ring[2 * i + 1] = len;
  ++q.used_idx;
}

inline void sim_net_model::publish_used(queue& q, std::uint16_t old, bool count_interrupt) {
  *reinterpret_cast<volatile std::uint16_t*>(q.used + 1) = q.used_idx;
  if (!count_interrupt)
    return;
  // The interrupt a device would raise (VIRTIO 1.2 2.7.7, 2.7.10).
  if (event_idx()) {
    const std::uint16_t used_event =
        *reinterpret_cast<volatile std::uint16_t*>(q.avail + 2 + q.size);
    if (split_queue::need_event(used_event, q.used_idx, old))
      ++interrupts;
  } else if (!(*reinterpret_cast<volatile std::uint16_t*>(q.avail) & avail_no_interrupt)) {
    ++interrupts;
  }
}

inline void sim_net_model::complete_checksum(const std::byte* hdr, std::vector<std::byte>& frame) {
  if (!(driver_features & feature::net_csum) || !(std::to_integer<int>(hdr[0]) & 1))
    return;
  std::uint16_t start, off;
  std::memcpy(&start, hdr + 6, 2);
  std::memcpy(&off, hdr + 8, 2);
  if (std::size_t{start} + off + 2 > frame.size())
    return;
  std::uint32_t sum = 0;
  for (std::size_t i = start; i < frame.size(); i += 2) {
    std::uint32_t w = std::to_integer<std::uint32_t>(frame[i]) << 8;
    if (i + 1 < frame.size())
      w |= std::to_integer<std::uint32_t>(frame[i + 1]);
    sum += w;
  }
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  const auto c = static_cast<std::uint16_t>(~sum);
  frame[start + off] = std::byte(static_cast<std::uint8_t>(c >> 8));
  frame[start + off + 1] = std::byte(static_cast<std::uint8_t>(c));
  ++csum_completed;
}

inline void sim_net_model::process_control() {
  auto& q = q_[control_index()];
  if (!live(q) || o_.ignore_control)
    return;
  while (q.next_avail != avail_idx(q)) {
    const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
    if (!check_chain(q, head))
      continue;
    ++control_commands;
    const virtio::desc& h = q.desc[head];
    const virtio::desc& data = q.desc[h.next];
    const virtio::desc& ack = q.desc[data.next];
    const auto* c = reinterpret_cast<const std::uint8_t*>(h.addr);
    std::uint16_t n = 0;
    std::memcpy(&n, reinterpret_cast<const void*>(data.addr), 2);
    std::uint8_t result = 1; // VIRTIO_NET_ERR
    if (h.len == 2 && c[0] == 4 && c[1] == 0 && data.len == 2 && n >= 1 && n <= o_.pairs &&
        !o_.refuse_pairs) {
      active_pairs = n;
      result = 0;
    }
    if (!(ack.flags & desc_write))
      violation("a control command's ack is not device-writable (5.1.6.5)");
    *reinterpret_cast<std::uint8_t*>(ack.addr) = result;
    push_used(q, head, 1);
  }
}

inline void sim_net_model::process_tx(std::uint16_t qi) {
  auto& from = q_[qi];
  if (!live(from))
    return;
  std::uint16_t heads[256];
  std::size_t nheads = 0;
  while (from.next_avail != avail_idx(from)) {
    const std::uint16_t head = from.avail[2 + (from.next_avail++ & (from.size - 1))];
    if (!check_chain(from, head))
      continue;
    if (!o_.record_tx) {
      heads[nheads++ & 255] = head;
      continue;
    }
    std::vector<std::byte> frame;
    std::size_t skip = 12;
    std::byte hdr[12]{};
    std::size_t hdr_got = 0;
    walk(from, head, [&](const virtio::desc& d) {
      auto* p = reinterpret_cast<const std::byte*>(d.addr);
      const std::size_t n = d.len;
      const std::size_t k = std::min(skip, n);
      std::memcpy(hdr + hdr_got, p, k);
      hdr_got += k;
      skip -= k;
      frame.insert(frame.end(), p + k, p + n);
    });
    if (from.desc[head].flags & desc_indirect)
      ++indirect_sent;
    if (hdr[1] != std::byte{0}) {
      segment(hdr, frame, static_cast<std::uint16_t>(qi / 2));
    } else {
      complete_checksum(hdr, frame);
      sent.push_back(std::move(frame));
      sent_pair.push_back(static_cast<std::uint16_t>(qi / 2));
    }
    heads[nheads++ & 255] = head;
  }
  if (event_idx())
    set_avail_event(from, from.next_avail); // notify me about the next one
  if (o_.reverse_tx_completion)
    for (std::size_t i = nheads; i-- > 0;)
      push_used(from, heads[i], 0);
  else
    for (std::size_t i = 0; i < nheads; ++i)
      push_used(from, heads[i], 0);
}

} // namespace vtr::virtio::testing
