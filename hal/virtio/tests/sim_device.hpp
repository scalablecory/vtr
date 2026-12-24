// A simulated virtio-net device: implements the transport concept with the register state
// machine of a modern virtio-pci device, and processes the driver's virtqueues in host
// memory (device addresses are host pointers). Faults can be injected. Models the offered
// features the driver may negotiate: EVENT_IDX (avail_event/used_event, counting the
// interrupts a real device would raise), CSUM (completes NEEDS_CSUM checksums on
// transmit), GUEST_CSUM (receive header flags chosen by the test), STATUS (link state),
// MRG_RXBUF (a frame spread over as many buffers as it needs, at most rx_buffer_limit
// bytes each, used together; num_buffers can be forged) and INDIRECT_DESC (indirect
// tables followed, and checked: no nesting, no NEXT beside INDIRECT, a length that is a
// multiple of 16).
#pragma once

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/net/segmentation.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio::testing {

// A machine::dma_domain over host memory (device addresses are host pointers) that keeps
// the books an IOMMU or bounce-buffer domain would: each mapping is a resource the driver
// must give back with the direction it took it with.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;

  long live = 0;        // lease mappings held now
  long live_static = 0; // map_static regions held now
  long capacity = -1;   // lease mappings available (-1: unlimited); past it: exhausted
  long refused = 0;     // maps refused (exhausted)
  long mismatched = 0;  // unmaps of an unmapped lease, or with another direction
  std::map<const std::byte*, direction> held;
  // A lease's mapping is a copy, made at map and written back at unmap, as with a bounce
  // pool: bytes a from_device mapping covers and the device does not write are lost.
  bool bounce = false;
  std::map<const std::byte*, std::vector<std::byte>> copies;

  static dma_addr address_of(const void* p) noexcept {
    return dma_addr{reinterpret_cast<std::uintptr_t>(p)};
  }
  std::expected<dma_addr, machine::dma_error> map(const lease& l, direction d) noexcept {
    if (capacity >= 0 && live >= capacity) {
      ++refused;
      return std::unexpected(machine::dma_error::exhausted);
    }
    const auto r = machine::dma_range(l);
    if (!held.emplace(r.data(), d).second)
      ++mismatched; // mapped twice without an unmap
    ++live;
    if (bounce) {
      auto& copy = copies[r.data()];
      copy.assign(r.begin(), r.end());
      if (d == direction::from_device)
        std::ranges::fill(copy, std::byte{0xd3});
      return address_of(copy.data());
    }
    return address_of(r.data());
  }
  void unmap(const lease& l, direction d) noexcept {
    const auto it = held.find(machine::dma_range(l).data());
    if (it == held.end() || it->second != d)
      ++mismatched;
    if (it != held.end())
      held.erase(it);
    if (const auto c = copies.find(machine::dma_range(l).data()); c != copies.end()) {
      if (d != direction::to_device)
        std::ranges::copy(c->second, machine::dma_range(l).data());
      copies.erase(c);
    }
    --live;
  }
  bool refuse_static = false; // memory outside the device's reach
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) noexcept {
    if (refuse_static)
      return std::unexpected(machine::dma_error::unaddressable);
    ++live_static;
    return address_of(s.data());
  }
  void unmap_static(std::span<const std::byte>) noexcept { --live_static; }
};
static_assert(machine::dma_domain<host_dma>);

class sim_net_device {
public:
  struct options {
    std::uint64_t features = feature::version_1 | feature::net_mac | feature::net_status |
                             feature::ring_event_idx | feature::net_csum | feature::net_guest_csum |
                             feature::net_mrg_rxbuf | feature::indirect_desc |
                             feature::net_host_tso4 | feature::net_host_tso6;
    std::uint16_t queue_max = 256;
    bool reject_features = false;
    bool reverse_tx_completion = false; // complete transmissions out of order
    bool corrupt_used_ids = false;      // report used ids that were never posted
    bool record_tx = true;              // keep transmitted frames in `sent` (benchmarks: no)
    std::uint16_t msix_vectors = 4;     // vectors the device takes
    bool config_changes_once = false;   // the generation moves during the first config read
    bool config_never_settles = false;  // the generation moves on every read
    bool never_resets = false;          // a write of 0 to the status never takes effect
    // Queue pairs (VIRTIO_NET_F_MQ with CTRL_VQ offered when above 1; at most max_pairs).
    std::uint16_t pairs = 1;
    bool refuse_pairs = false;   // answer VQ_PAIRS_SET with VIRTIO_NET_ERR
    bool ignore_control = false; // never answer a control command
    // max_virtqueue_pairs as the configuration reports it (-1: `pairs`); a device that
    // reports more than it has, or a value outside 1..0x8000 (5.1.4.2).
    std::int32_t reported_pairs = -1;
  };
  static constexpr std::uint16_t max_pairs = 8;
  unsigned generation_reads = 0;
  bool stuck_reset = false; // from now on, resets never complete (as options::never_resets)
  bool gone = false;        // left the bus: the status reads all ones, and no reset completes
  sim_net_device() : o_() {}
  explicit sim_net_device(options o) : o_(o) {
    if (o_.pairs > 1)
      o_.features |= (1ull << 17) | (1ull << 22); // CTRL_VQ, MQ
  }

  // --- transport ---------------------------------------------------------------------------
  bool reset() noexcept {
    ++resets;
    if (o_.never_resets || stuck_reset || gone)
      return false; // status never reads back 0; the device keeps its rings
    status_ = 0;
    for (auto& q : q_)
      q = {};
    active_pairs = 1;
    return true;
  }
  std::uint8_t status() noexcept { return gone ? status::absent : status_; }
  void set_status(std::uint8_t s) noexcept {
    // VIRTIO 1.2 2.1.2: bits are never cleared, and after FAILED only a reset follows;
    // 3.1.1: ACKNOWLEDGE, DRIVER, FEATURES_OK, DRIVER_OK in that order.
    if (status_ & ~s)
      violation("a device status bit was cleared (2.1.2)");
    if (status_ & status::failed)
      violation("device status written after FAILED without a reset (2.1.2)");
    const std::uint8_t added = s & ~status_;
    if (((added & status::driver) && !(s & status::acknowledge)) ||
        ((added & status::features_ok) && !(s & status::driver)) ||
        ((added & status::driver_ok) && !(s & status::features_ok)))
      violation("device status bits set out of order (3.1.1)");
    if ((s & status::features_ok) && !(status_ & status::features_ok)) {
      // Accept only a subset of what was offered, with VERSION_1.
      if (o_.reject_features || (driver_features & ~o_.features) ||
          !(driver_features & feature::version_1))
        s = static_cast<std::uint8_t>(s & ~status::features_ok);
    }
    status_ = s;
  }
  std::uint64_t device_features() noexcept { return o_.features; }
  void set_driver_features(std::uint64_t f) noexcept {
    if (status_ & status::features_ok)
      violation("features written after FEATURES_OK (3.1.1)");
    if (f & ~o_.features)
      violation("a feature the device did not offer was accepted (2.2.1)");
    driver_features = f;
  }
  // Pairs' queues 0 to 2 * pairs - 1, then the control queue (with MQ).
  std::uint16_t queue_max(std::uint16_t q) noexcept {
    if (q < 2 * o_.pairs)
      return o_.queue_max;
    return q == control_index() && o_.pairs > 1 ? 64 : 0;
  }
  bool setup_queue(std::uint16_t q, std::uint16_t size, dma_addr da, dma_addr aa, dma_addr ua,
                   std::uint16_t vector) noexcept {
    const std::uint64_t d = da.value, a = aa.value, u = ua.value;
    if (q >= queue_count || queue_max(q) == 0) {
      violation("a queue the device does not have was set up (4.1.4.3)");
      return false;
    }
    auto& s = q_[q];
    if (size == 0 || (size & (size - 1)) || size > queue_max(q))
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
  void enable_queue(std::uint16_t q) noexcept { q_[q].enabled = true; }
  bool set_config_vector(std::uint16_t v) noexcept { return v == no_vector || v < o_.msix_vectors; }
  void notify(std::uint16_t q) noexcept {
    ++notifications;
    if (!(status_ & status::driver_ok))
      violation("a notification before DRIVER_OK (3.1.1)");
#if defined(VTR_BARRIER_TRACE)
    if (!ordering_.ordered()) // decision 0095
      violation("a notification with no dma_wmb or dma_mb since the last one");
#endif
    if (o_.pairs > 1 && q == control_index()) {
      process_control();
      return;
    }
    if (q < 2 * o_.pairs && !(q & 1))
      q_[q].starved = false; // QEMU flushes the frames it held back
    if (q < 2 * o_.pairs && (q & 1) && !hold_tx)
      process_tx(q);
  }
  // A device that stops consuming its transmit queue (the ring fills), then catches up:
  // set hold_tx, then call release_tx().
  bool hold_tx = false;
  void release_tx() {
    hold_tx = false;
    for (std::uint16_t p = 0; p < o_.pairs; ++p)
      process_tx(static_cast<std::uint16_t>(2 * p + 1));
  }
  std::uint8_t config8(std::uint16_t off) noexcept {
    if (off < 6)
      return mac[off];
    if (off == 8 || off == 9) { // max_virtqueue_pairs (le16)
      const auto p =
          o_.reported_pairs >= 0 ? static_cast<std::uint16_t>(o_.reported_pairs) : o_.pairs;
      return static_cast<std::uint8_t>(off == 8 ? p : p >> 8);
    }
    return off == 6 && link ? 1 : 0; // status: VIRTIO_NET_S_LINK_UP
  }
  std::uint16_t config16(std::uint16_t off) noexcept {
    return static_cast<std::uint16_t>(config8(off) | config8(static_cast<std::uint16_t>(off + 1))
                                                         << 8);
  }
  // Changes once while the driver reads, if asked to, so the driver must read again.
  std::uint8_t config_generation() noexcept {
    ++generation_reads;
    if ((o_.config_changes_once && generation_reads == 2) || o_.config_never_settles)
      ++generation_;
    return generation_;
  }
  std::uint8_t isr() noexcept {
    ++isr_reads;
    return 0;
  }

  // --- the wire ------------------------------------------------------------------------------
  // Delivers a frame into the next available receive buffer of `pair`'s receive queue;
  // false if none (or the pair is not in use: the device uses pairs past the first only
  // after VQ_PAIRS_SET, 5.1.6.5.5).
  bool deliver(std::span<const std::byte> frame, std::uint16_t pair = 0) {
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
  // Mergeable receive buffers (VIRTIO 1.2 5.1.6.4): at most this many bytes, header
  // included, go into each buffer (0: as many as it holds), so a frame can be spread
  // over several; and the num_buffers written into the header (-1: the true count).
  std::size_t rx_buffer_limit = 0;
  int force_num_buffers = -1;
  // The next mergeable packet's first used entry gets a length past its buffer (2.7.8),
  // its other entries the true ones (a device that corrupts one entry; review P9D-6).
  bool overlong_first_len = false;
  // Or an id naming no buffer (its buffer is then never returned).
  bool bad_first_id = false;

  std::deque<std::vector<std::byte>> sent;
  std::deque<std::uint16_t> sent_pair; // the pair each frame in `sent` went out on
  std::uint16_t active_pairs = 1;      // set by VQ_PAIRS_SET
  unsigned control_commands = 0;

  // --- a hostile device (fuzzing) ------------------------------------------------------------
  // Writes a used entry with any id and length into queue `qi` (0 receive, 1 transmit) and
  // publishes it, whether or not that buffer was ever posted.
  void inject_used(unsigned qi, std::uint16_t id, std::uint32_t len) noexcept {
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
  // Moves the published used index by `delta` without writing entries (stale or garbage
  // entries become visible, or entries are taken back).
  void skew_used(unsigned qi, std::uint16_t delta) noexcept {
    queue& q = q_[qi < 2 ? qi & 1 : qi % queue_count];
    if (!live(q))
      return;
    q.used_idx = static_cast<std::uint16_t>(q.used_idx + delta);
    *reinterpret_cast<volatile std::uint16_t*>(q.used + 1) = q.used_idx;
  }
  std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
  std::uint64_t driver_features = 0;
  unsigned resets = 0, notifications = 0, interrupts = 0, rx_dropped = 0, csum_completed = 0,
           isr_reads = 0, indirect_sent = 0, // frames sent through an indirect table
      gso_frames = 0, gso_pieces = 0;        // frames with gso_type set, and what they made
  std::uint8_t rx_flags = 0;                 // virtio_net_hdr flags put on received frames
  bool link = true;

  [[nodiscard]] bool driver_ok() const noexcept { return status_ & status::driver_ok; }
  // The MSI-X vector queue `q` was set up with.
  [[nodiscard]] std::uint16_t vector_of(std::uint16_t q) const noexcept { return q_[q].vector; }
  // Whether queue `q` was enabled (queue_enable written) since the last reset.
  [[nodiscard]] bool enabled(std::uint16_t q) const noexcept { return q_[q].enabled; }
  // Driver-side rules of VIRTIO 1.2 broken so far (the device checks them on every
  // access; a conforming driver leaves this empty). With VTR_BARRIER_TRACE (the tests),
  // a notification with no store-ordering barrier since the last one is one too.
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_;
#endif
  // The device hit an error it cannot recover from (VIRTIO 1.2 2.1.2): it sets
  // DEVICE_NEEDS_RESET and signals a configuration change.
  void enter_needs_reset() noexcept { status_ |= status::needs_reset; }

private:
  struct queue {
    std::uint16_t size = 0;
    virtio::desc* desc = nullptr;
    std::uint16_t* avail = nullptr;
    std::uint16_t* used = nullptr;
    std::uint16_t vector = no_vector;
    bool enabled = false;
    bool starved = false; // receive: found empty, closed until notified
    std::uint16_t next_avail = 0;
    std::uint16_t used_idx = 0;
  };
  bool live(const queue& q) const noexcept {
    return (status_ & status::driver_ok) && q.enabled && q.size;
  }
  std::uint16_t avail_idx(const queue& q) noexcept {
    const auto a = *reinterpret_cast<volatile std::uint16_t*>(q.avail + 1);
    // 2.7.13: the available index only moves forward, at most a queue's worth ahead.
    if (static_cast<std::uint16_t>(a - q.next_avail) > q.size)
      violation("the available index moved back, or over a queue ahead (2.7.13)");
    return a;
  }
  // Visits the descriptors of the chain at `head` in order, an indirect descriptor's table
  // in its place, checking 2.7.5, 2.7.5.1 and 2.7.5.3: readable descriptors before
  // writable ones; no loops or chains longer than the queue; INDIRECT only when
  // negotiated, never with NEXT, never inside a table, and a table length that is a
  // nonzero multiple of 16. False (after the violation) for a chain the device cannot
  // follow; it is then not used.
  template <class Visit>
  bool walk(const queue& q, std::uint16_t head, Visit&& visit) {
    bool writable = false;
    const auto step = [&](const virtio::desc& d) {
      if (writable && !(d.flags & desc_write))
        violation("a device-readable descriptor after a writable one (2.7.5.1)");
      writable |= (d.flags & desc_write) != 0;
      visit(d);
    };
    std::uint16_t i = head;
    for (std::uint32_t n = 0;; ++n) {
      if (i >= q.size || n >= q.size) {
        violation("a descriptor chain leaves the table, loops or outgrows the queue (2.7.5.1)");
        return false;
      }
      const virtio::desc& d = q.desc[i];
      if (d.flags & desc_indirect) {
        if (!(driver_features & feature::indirect_desc)) {
          violation("an INDIRECT descriptor without VIRTIO_F_INDIRECT_DESC (2.7.5.3)");
          return false;
        }
        if (d.flags & desc_next) {
          violation("an INDIRECT descriptor with NEXT set (2.7.5.3.1)");
          return false;
        }
        if (d.len == 0 || d.len % 16) {
          violation("an indirect table length not a multiple of 16 (2.7.5.3.1)");
          return false;
        }
        const auto* table = reinterpret_cast<const virtio::desc*>(d.addr);
        const std::uint32_t count = d.len / 16;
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
      step(d);
      if (!(d.flags & desc_next))
        return true;
      i = d.next;
    }
  }
  bool check_chain(const queue& q, std::uint16_t head) {
    return walk(q, head, [](const virtio::desc&) {});
  }
  // Bytes the device may write into the chain at `head` (checked).
  std::size_t writable_bytes(const queue& q, std::uint16_t head) {
    std::size_t n = 0;
    walk(q, head, [&](const virtio::desc& d) {
      if (d.flags & desc_write)
        n += d.len;
    });
    return n;
  }
  // A received packet: its header, then its frame.
  struct packet {
    std::span<const std::byte> hdr, frame;
    [[nodiscard]] std::size_t size() const noexcept { return hdr.size() + frame.size(); }
    // Copies n bytes from offset `pos` of the packet to `dst`.
    void copy(std::byte* dst, std::size_t pos, std::size_t n) const noexcept {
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
  };
  // Writes `p` from offset `from` into the writable descriptors of the chain at `head`, at
  // most `limit` bytes; returns the bytes written.
  std::size_t fill(const queue& q, std::uint16_t head, const packet& p, std::size_t from,
                   std::size_t limit) {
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
  std::vector<std::uint16_t> heads_; // deliver_mergeable's, kept to reuse its storage
  // As many buffers as the packet needs, each written up to rx_buffer_limit, used together
  // (5.1.6.4.2): none is taken unless all are there (QEMU checks first, then waits for a
  // notification, as for an empty queue).
  bool deliver_mergeable(queue& q, std::byte (&hdr)[12], std::span<const std::byte> frame) {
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
  void violation(const char* what) {
    if (violations.size() < 16)
      violations.push_back(what);
  }
  bool event_idx() const noexcept { return driver_features & feature::ring_event_idx; }
  static void set_avail_event(queue& q, std::uint16_t v) noexcept {
    *reinterpret_cast<volatile std::uint16_t*>(q.used + 2 + 4 * std::size_t{q.size}) = v;
  }
  void push_used(queue& q, std::uint16_t id, std::uint32_t len, bool count_interrupt = false) {
    const std::uint16_t old = q.used_idx;
    write_used(q, id, len);
    publish_used(q, old, count_interrupt);
  }
  // An entry at the device's used index, not yet visible to the driver.
  void write_used(queue& q, std::uint16_t id, std::uint32_t len) {
    auto* ring = reinterpret_cast<std::uint32_t*>(q.used + 2);
    const std::uint16_t i = q.used_idx & (q.size - 1);
    ring[2 * i] = o_.corrupt_used_ids ? 0xfffe : id;
    ring[2 * i + 1] = len;
    ++q.used_idx;
  }
  // Makes the entries written since `old` visible at once.
  void publish_used(queue& q, std::uint16_t old, bool count_interrupt) {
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
  // A frame with gso_type set (VIRTIO 1.2 5.1.6.2): the driver's header checked against
  // 5.1.6.2.1, then the frame cut as a device would (net::segment_tcp_frame), each piece
  // into `sent`. A frame breaking a rule is recorded as a violation and dropped.
  void segment(const std::byte* hdr, const std::vector<std::byte>& frame, std::uint16_t pair) {
    ++gso_frames;
    const auto type = std::to_integer<std::uint8_t>(hdr[1]);
    std::uint16_t hdr_len, gso_size, start, off;
    std::memcpy(&hdr_len, hdr + 2, 2);
    std::memcpy(&gso_size, hdr + 4, 2);
    std::memcpy(&start, hdr + 6, 2);
    std::memcpy(&off, hdr + 8, 2);
    const bool v4 = type == 1, v6 = type == 4;
    if (!v4 && !v6)
      return violation("a gso_type this device does not take (5.1.6.2.1)");
    if (!(driver_features & (v4 ? feature::net_host_tso4 : feature::net_host_tso6)))
      return violation("gso_type without its HOST_TSO feature (5.1.6.2.1)");
    if (!(std::to_integer<int>(hdr[0]) & 1))
      return violation("gso_type without NEEDS_CSUM (5.1.6.2.1)");
    if (gso_size == 0)
      return violation("gso_type with a gso_size of 0 (5.1.6.2.1)");
    const std::size_t ip_len =
        v4 ? std::size_t{std::to_integer<std::uint8_t>(frame[14]) & 0xfu} * 4 : 40;
    const std::size_t tcp = 14 + ip_len;
    if (frame.size() < tcp + 20 || start != tcp || off != 16)
      return violation("csum_start and csum_offset do not name the TCP checksum");
    const std::size_t headers =
        tcp + std::size_t{std::to_integer<std::uint8_t>(frame[tcp + 12])} / 16 * 4;
    if (hdr_len < headers)
      return violation("hdr_len shorter than the headers (5.1.6.2.1)");
    if (!net::partial_checksum_ok(frame))
      return violation("the checksum field is not the pseudo-header sum (5.1.6.2.1)");
    std::vector<std::byte> scratch(headers + gso_size);
    net::segment_tcp_frame(frame, gso_size, scratch, [&](std::span<const std::byte> piece) {
      sent.emplace_back(piece.begin(), piece.end());
      sent_pair.push_back(pair);
      ++gso_pieces;
    });
  }
  // Completes a NEEDS_CSUM checksum: the ones' complement sum from csum_start to the end,
  // complemented, at csum_start + csum_offset.
  void complete_checksum(const std::byte* hdr, std::vector<std::byte>& frame) {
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
  std::uint16_t control_index() const noexcept { return static_cast<std::uint16_t>(2 * o_.pairs); }
  // One command per chain: class, command | data | ack (the driver's three descriptors).
  void process_control() {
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
  void process_tx(std::uint16_t qi) {
    auto& q = q_[qi];
    if (!live(q))
      return;
    std::uint16_t heads[256];
    std::size_t nheads = 0;
    while (q.next_avail != avail_idx(q)) {
      const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
      if (!check_chain(q, head))
        continue;
      if (!o_.record_tx) {
        heads[nheads++ & 255] = head;
        continue;
      }
      std::vector<std::byte> frame;
      std::size_t skip = 12;
      std::byte hdr[12]{};
      std::size_t hdr_got = 0;
      walk(q, head, [&](const virtio::desc& d) {
        auto* p = reinterpret_cast<const std::byte*>(d.addr);
        const std::size_t n = d.len;
        const std::size_t k = std::min(skip, n);
        std::memcpy(hdr + hdr_got, p, k);
        hdr_got += k;
        skip -= k;
        frame.insert(frame.end(), p + k, p + n);
      });
      if (q.desc[head].flags & desc_indirect)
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
      set_avail_event(q, q.next_avail); // notify me about the next one
    if (o_.reverse_tx_completion)
      for (std::size_t i = nheads; i-- > 0;)
        push_used(q, heads[i], 0);
    else
      for (std::size_t i = 0; i < nheads; ++i)
        push_used(q, heads[i], 0);
  }

  static constexpr std::uint16_t queue_count = 2 * max_pairs + 1;
  options o_;
  std::uint8_t status_ = 0;
  std::uint8_t generation_ = 0;
  queue q_[queue_count]{};
};
static_assert(transport<sim_net_device>);

} // namespace vtr::virtio::testing
