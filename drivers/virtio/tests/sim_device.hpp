// A simulated virtio-net device: implements the transport concept with the register state
// machine of a modern virtio-pci device, and processes the driver's virtqueues in host
// memory (device addresses are host pointers). Faults can be injected.
#pragma once

#include <cstring>
#include <deque>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio::testing {

struct host_dma {
  device_address map(const lease& l) noexcept {
    return {reinterpret_cast<std::uint64_t>(l.bytes().data())};
  }
  void unmap(const lease&) noexcept {}
  static std::uint64_t address_of(const void* p) noexcept {
    return reinterpret_cast<std::uint64_t>(p);
  }
};

class sim_net_device {
public:
  struct options {
    std::uint64_t features =
        feature::version_1 | feature::net_mac | feature::net_status | (1ull << 15);
    std::uint16_t queue_max = 256;
    bool reject_features = false;
    bool reverse_tx_completion = false; // complete transmissions out of order
    bool corrupt_used_ids = false;      // report used ids that were never posted
  };
  sim_net_device() : o_() {}
  explicit sim_net_device(options o) : o_(o) {}

  // --- transport ---------------------------------------------------------------------------
  void reset() noexcept {
    status_ = 0;
    for (auto& q : q_)
      q = {};
    ++resets;
  }
  std::uint8_t status() noexcept { return status_; }
  void set_status(std::uint8_t s) noexcept {
    if ((s & status::features_ok) && !(status_ & status::features_ok)) {
      // Accept only a subset of what was offered, with VERSION_1.
      if (o_.reject_features || (driver_features & ~o_.features) ||
          !(driver_features & feature::version_1))
        s = static_cast<std::uint8_t>(s & ~status::features_ok);
    }
    status_ = s;
  }
  std::uint64_t device_features() noexcept { return o_.features; }
  void set_driver_features(std::uint64_t f) noexcept { driver_features = f; }
  std::uint16_t queue_max(std::uint16_t q) noexcept { return q < 2 ? o_.queue_max : 0; }
  void setup_queue(std::uint16_t q, std::uint16_t size, std::uint64_t d, std::uint64_t a,
                   std::uint64_t u, std::uint16_t vector) noexcept {
    auto& s = q_[q];
    s.size = size;
    s.desc = reinterpret_cast<virtio::desc*>(d);
    s.avail = reinterpret_cast<std::uint16_t*>(a);
    s.used = reinterpret_cast<std::uint16_t*>(u);
    s.vector = vector;
  }
  void enable_queue(std::uint16_t q) noexcept { q_[q].enabled = true; }
  void set_config_vector(std::uint16_t) noexcept {}
  void notify(std::uint16_t q) noexcept {
    ++notifications;
    if (q == 1)
      process_tx();
  }
  std::uint8_t config8(std::uint16_t off) noexcept { return off < 6 ? mac[off] : 0; }
  std::uint8_t isr() noexcept { return 0; }

  // --- the wire ------------------------------------------------------------------------------
  // Delivers a frame into the next available receive buffer; false if none.
  bool deliver(std::span<const std::byte> frame) {
    auto& q = q_[0];
    if (!live(q) || q.next_avail == avail_idx(q)) {
      ++rx_dropped;
      return false;
    }
    const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
    // Write header (num_buffers = 1) then data into the writable chain.
    std::byte hdr[12]{};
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
    push_used(q, head, static_cast<std::uint32_t>(12 + data_done));
    ++interrupts;
    return true;
  }

  std::deque<std::vector<std::byte>> sent;
  std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
  std::uint64_t driver_features = 0;
  unsigned resets = 0, notifications = 0, interrupts = 0, rx_dropped = 0;

  [[nodiscard]] bool driver_ok() const noexcept { return status_ & status::driver_ok; }

private:
  struct queue {
    std::uint16_t size = 0;
    virtio::desc* desc = nullptr;
    std::uint16_t* avail = nullptr;
    std::uint16_t* used = nullptr;
    std::uint16_t vector = no_vector;
    bool enabled = false;
    std::uint16_t next_avail = 0;
    std::uint16_t used_idx = 0;
  };
  bool live(const queue& q) const noexcept {
    return (status_ & status::driver_ok) && q.enabled && q.size;
  }
  static std::uint16_t avail_idx(const queue& q) noexcept {
    return *reinterpret_cast<volatile std::uint16_t*>(q.avail + 1);
  }
  void push_used(queue& q, std::uint16_t id, std::uint32_t len) {
    auto* ring = reinterpret_cast<std::uint32_t*>(q.used + 2);
    const std::uint16_t i = q.used_idx & (q.size - 1);
    ring[2 * i] = o_.corrupt_used_ids ? 0xfffe : id;
    ring[2 * i + 1] = len;
    ++q.used_idx;
    *reinterpret_cast<volatile std::uint16_t*>(q.used + 1) = q.used_idx;
  }
  void process_tx() {
    auto& q = q_[1];
    if (!live(q))
      return;
    std::vector<std::uint16_t> heads;
    while (q.next_avail != avail_idx(q)) {
      const std::uint16_t head = q.avail[2 + (q.next_avail++ & (q.size - 1))];
      std::vector<std::byte> frame;
      std::size_t skip = 12;
      for (std::uint16_t i = head;;) {
        virtio::desc& d = q.desc[i];
        auto* p = reinterpret_cast<const std::byte*>(d.addr);
        std::size_t n = d.len;
        const std::size_t k = std::min(skip, n);
        skip -= k;
        frame.insert(frame.end(), p + k, p + n);
        if (!(d.flags & desc_next))
          break;
        i = d.next;
      }
      sent.push_back(std::move(frame));
      heads.push_back(head);
    }
    if (o_.reverse_tx_completion)
      for (auto it = heads.rbegin(); it != heads.rend(); ++it)
        push_used(q, *it, 0);
    else
      for (auto h : heads)
        push_used(q, h, 0);
  }

  options o_;
  std::uint8_t status_ = 0;
  queue q_[2]{};
};
static_assert(transport<sim_net_device>);

} // namespace vtr::virtio::testing
