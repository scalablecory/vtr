// A simulated virtio-net device: implements the transport concept with the register state
// machine of a modern virtio-pci device, and processes the driver's virtqueues in host
// memory (device addresses are host pointers). Faults can be injected. Models the offered
// features the driver may negotiate: EVENT_IDX (avail_event/used_event, counting the
// interrupts a real device would raise), CSUM (completes NEEDS_CSUM checksums on
// transmit), GUEST_CSUM (receive header flags chosen by the test) and STATUS (link state).
#pragma once

#include <cstring>
#include <deque>
#include <map>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>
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
    return address_of(r.data());
  }
  void unmap(const lease& l, direction d) noexcept {
    const auto it = held.find(machine::dma_range(l).data());
    if (it == held.end() || it->second != d)
      ++mismatched;
    if (it != held.end())
      held.erase(it);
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
                             (1ull << 15);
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
  };
  static constexpr std::uint16_t max_pairs = 8;
  unsigned generation_reads = 0;
  bool stuck_reset = false; // from now on, resets never complete (as options::never_resets)
  sim_net_device() : o_() {}
  explicit sim_net_device(options o) : o_(o) {
    if (o_.pairs > 1)
      o_.features |= (1ull << 17) | (1ull << 22); // CTRL_VQ, MQ
  }

  // --- transport ---------------------------------------------------------------------------
  bool reset() noexcept {
    ++resets;
    if (o_.never_resets || stuck_reset)
      return false; // status never reads back 0; the device keeps its rings
    status_ = 0;
    for (auto& q : q_)
      q = {};
    active_pairs = 1;
    return true;
  }
  std::uint8_t status() noexcept { return status_; }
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
    if (off == 8 || off == 9) // max_virtqueue_pairs (le16)
      return static_cast<std::uint8_t>(off == 8 ? o_.pairs : o_.pairs >> 8);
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
    const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
    if (!check_chain(q, head))
      return false;
    // Write header (num_buffers = 1) then data into the writable chain.
    std::byte hdr[12]{};
    hdr[0] = std::byte{rx_flags};
    hdr[10] = std::byte{1};
    std::size_t hdr_done = 0, data_done = 0;
    for (std::uint16_t i = head;;) {
      virtio::desc& d = q.desc[i];
      if (!(d.flags & desc_write))
        break;
      auto* p = reinterpret_cast<std::byte*>(d.addr);
      std::size_t room = d.len;
      if (hdr_done < 12) {
        const std::size_t n = std::min<std::size_t>(12 - hdr_done, room);
        std::memcpy(p, hdr + hdr_done, n);
        hdr_done += n;
        p += n;
        room -= n;
      }
      const std::size_t n = std::min<std::size_t>(frame.size() - data_done, room);
      std::memcpy(p, frame.data() + data_done, n);
      data_done += n;
      if (!(d.flags & desc_next))
        break;
      i = d.next;
    }
    push_used(q, head, static_cast<std::uint32_t>(12 + data_done), true);
    if (event_idx())
      set_avail_event(q, static_cast<std::uint16_t>(q.next_avail + q.size)); // no rx kicks
    return true;
  }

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
           isr_reads = 0;
  std::uint8_t rx_flags = 0; // virtio_net_hdr flags put on received frames
  bool link = true;

  [[nodiscard]] bool driver_ok() const noexcept { return status_ & status::driver_ok; }
  // The MSI-X vector queue `q` was set up with.
  [[nodiscard]] std::uint16_t vector_of(std::uint16_t q) const noexcept { return q_[q].vector; }
  // Driver-side rules of VIRTIO 1.2 broken so far (the device checks them on every
  // access; a conforming driver leaves this empty).
  std::vector<const char*> violations;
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
  // 2.7.5, 2.7.5.1: readable descriptors before writable ones; no INDIRECT (never
  // negotiated); no loops or chains longer than the queue.
  // False for a chain the device cannot follow (it is then not used).
  bool check_chain(const queue& q, std::uint16_t head) noexcept {
    bool writable = false;
    std::uint16_t i = head;
    for (std::uint32_t n = 0;; ++n) {
      if (i >= q.size || n >= q.size) {
        violation("a descriptor chain leaves the table, loops or outgrows the queue (2.7.5.1)");
        return false;
      }
      const virtio::desc& d = q.desc[i];
      if (d.flags & 4)
        violation("an INDIRECT descriptor without VIRTIO_F_INDIRECT_DESC (2.7.5.3)");
      if (writable && !(d.flags & desc_write))
        violation("a device-readable descriptor after a writable one (2.7.5.1)");
      writable |= (d.flags & desc_write) != 0;
      if (!(d.flags & desc_next))
        return true;
      i = d.next;
    }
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
    auto* ring = reinterpret_cast<std::uint32_t*>(q.used + 2);
    const std::uint16_t i = q.used_idx & (q.size - 1);
    ring[2 * i] = o_.corrupt_used_ids ? 0xfffe : id;
    ring[2 * i + 1] = len;
    const std::uint16_t old = q.used_idx;
    ++q.used_idx;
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
      for (std::uint16_t i = head;;) {
        virtio::desc& d = q.desc[i];
        auto* p = reinterpret_cast<const std::byte*>(d.addr);
        std::size_t n = d.len;
        const std::size_t k = std::min(skip, n);
        std::memcpy(hdr + hdr_got, p, k);
        hdr_got += k;
        skip -= k;
        frame.insert(frame.end(), p + k, p + n);
        if (!(d.flags & desc_next))
          break;
        i = d.next;
      }
      complete_checksum(hdr, frame);
      sent.push_back(std::move(frame));
      sent_pair.push_back(static_cast<std::uint16_t>(qi / 2));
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
