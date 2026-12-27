// A simulated virtio-blk device: the modern virtio-pci register state machine (as
// sim_net_model.hpp's net device), one request queue processed against a RAM disk, and the
// device-side rules of VIRTIO 1.2 5.2 checked on every request (header readable and 16
// bytes, status writable and last, data direction matching the type, no data on a flush).
// Device addresses are host pointers (host_dma). Faults: a status to answer with, a short
// used length, used entries for ids never posted, completions held back or answered in
// reverse order, DEVICE_NEEDS_RESET, a reset that never completes, an unsettled
// configuration generation. Not for images.
#pragma once

#include <cstring>
#include <deque>
#include <vector>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio::testing {

using machine::testing::host_dma;

// The device (above). It does not move while a driver runs.
class sim_blk_device {
public:
  // What the device offers, and the faults that it has from the start.
  struct options {
    std::uint64_t features = feature::version_1 | feature::ring_event_idx | blk_feature::size_max |
                             blk_feature::seg_max | blk_feature::blk_size | blk_feature::flush;
    std::uint64_t capacity_sectors = 2048; // 1 MiB
    std::uint32_t blk_size = 512;
    std::uint32_t size_max = 65536;
    std::uint32_t seg_max = 8;
    std::uint16_t queue_max = 256;
    std::uint16_t msix_vectors = 4;
    bool reject_features = false;
    bool never_resets = false;
    bool config_never_settles = false;
  };
  sim_blk_device() : sim_blk_device(options{}) {}
  explicit sim_blk_device(options chosen) : disk(chosen.capacity_sectors * 512), o_(chosen) {}

  // --- transport -------------------------------------------------------------------------
  bool gone = false; // left the bus: every read is all ones, so a reset never completes
  bool reset() noexcept {
    ++resets;
    if (o_.never_resets || gone)
      return false;
    status_ = 0;
    q_ = {};
    held.clear();
    return true;
  }
  std::uint8_t status() noexcept { return gone ? status::absent : status_; }
  void set_status(std::uint8_t to) noexcept {
    if (status_ & ~to)
      violation("a device status bit was cleared (2.1.2)");
    const std::uint8_t added = to & ~status_;
    if (((added & status::driver) && !(to & status::acknowledge)) ||
        ((added & status::features_ok) && !(to & status::driver)) ||
        ((added & status::driver_ok) && !(to & status::features_ok)))
      violation("device status bits set out of order (3.1.1)");
    if ((to & status::features_ok) && !(status_ & status::features_ok) &&
        (o_.reject_features || (driver_features & ~o_.features) ||
         !(driver_features & feature::version_1)))
      to = static_cast<std::uint8_t>(to & ~status::features_ok);
    status_ = to;
  }
  std::uint64_t device_features() noexcept { return o_.features; }
  void set_driver_features(std::uint64_t accepted) noexcept {
    if (status_ & status::features_ok)
      violation("features written after FEATURES_OK (3.1.1)");
    if (accepted & ~o_.features)
      violation("a feature the device did not offer was accepted (2.2.1)");
    driver_features = accepted;
  }
  std::uint16_t queue_max(std::uint16_t index) noexcept { return index == 0 ? o_.queue_max : 0; }
  bool setup_queue(std::uint16_t index, std::uint16_t size, dma_addr da, dma_addr aa, dma_addr ua,
                   std::uint16_t vector) noexcept {
    if (index != 0) {
      violation("a queue the device does not have was set up (4.1.4.3)");
      return false;
    }
    if (size == 0 || (size & (size - 1)) || size > o_.queue_max)
      violation("queue size not a power of two, or over the maximum (4.1.4.3.2)");
    q_.size = size;
    q_.desc = reinterpret_cast<desc*>(da.value);
    q_.avail = reinterpret_cast<std::uint16_t*>(aa.value);
    q_.used = reinterpret_cast<std::uint16_t*>(ua.value);
    q_.vector = vector;
    return vector == no_vector || vector < o_.msix_vectors;
  }
  void enable_queue(std::uint16_t) noexcept { q_.enabled = true; }
  bool set_config_vector(std::uint16_t vector) noexcept {
    return vector == no_vector || vector < o_.msix_vectors;
  }
  void notify(std::uint16_t index) noexcept {
    ++notifications;
    if (!(status_ & status::driver_ok))
      violation("a notification before DRIVER_OK (3.1.1)");
    if (index != 0)
      violation("a notification for a queue the device does not have");
#if defined(VTR_BARRIER_TRACE)
    if (!ordering_.ordered()) // decision 0095
      violation("a notification with no dma_wmb or dma_mb since the last one");
#endif
    take_requests();
    if (!hold)
      answer_held();
  }
  std::uint8_t config8(std::uint16_t off) noexcept {
    std::uint8_t b[64]{};
    config_bytes(b);
    return off < 64 ? b[off] : 0;
  }
  std::uint16_t config16(std::uint16_t off) noexcept {
    return static_cast<std::uint16_t>(config8(off) | config8(static_cast<std::uint16_t>(off + 1))
                                                         << 8);
  }
  std::uint32_t config32(std::uint16_t off) noexcept {
    if (off % 4)
      violation("a 32-bit configuration read that is not aligned (4.1.3.1)");
    std::uint8_t b[64]{};
    config_bytes(b);
    std::uint32_t v = 0;
    if (off + 4u <= 64)
      std::memcpy(&v, b + off, 4);
    return v;
  }
  std::uint8_t config_generation() noexcept {
    if (o_.config_never_settles)
      ++generation_;
    return generation_;
  }
  std::uint8_t isr() noexcept { return 0; }

  // --- the device's behaviour ------------------------------------------------------------
  // Requests are taken when notified; with `hold` they are answered only by release().
  bool hold = false;
  bool reverse = false;    // answer held requests newest first
  int force_status = -1;   // answer every request with this status (-1: the real one)
  bool short_used = false; // report a used length one byte short
  void release() {
    hold = false;
    answer_held();
  }
  // Answers one of those that are held.
  void release_one() {
    if (!held.empty())
      answer_one();
  }
  // Those that are held are never answered; the ones after them are.
  void forget_held() noexcept { held.clear(); }
  // Publishes a used entry with any id and length.
  void inject_used(std::uint16_t id, std::uint32_t len) noexcept { push_used(id, len); }
  void enter_needs_reset() noexcept { status_ |= status::needs_reset; }

  std::vector<std::byte> disk;
  std::uint64_t driver_features = 0;
  unsigned resets = 0, notifications = 0, interrupts = 0, reads = 0, writes = 0, flushes = 0;
  std::size_t flushed_writes = 0; // writes covered by the last flush
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_; // a store-ordering barrier before each notification
#endif
  [[nodiscard]] bool driver_ok() const noexcept { return status_ & status::driver_ok; }
  [[nodiscard]] std::size_t pending() const noexcept { return held.size(); }

private:
  struct queue {
    std::uint16_t size = 0;
    virtio::desc* desc = nullptr;
    std::uint16_t* avail = nullptr;
    std::uint16_t* used = nullptr;
    std::uint16_t vector = no_vector;
    bool enabled = false;
    std::uint16_t next_avail = 0, used_idx = 0;
  };
  struct request {
    std::uint16_t head;
    std::uint32_t len;
  };
  void violation(const char* what) { violations.push_back(what); }
  void config_bytes(std::uint8_t* b) const noexcept {
    std::memcpy(b + blk_cfg::capacity, &o_.capacity_sectors, 8);
    std::memcpy(b + blk_cfg::size_max, &o_.size_max, 4);
    std::memcpy(b + blk_cfg::seg_max, &o_.seg_max, 4);
    std::memcpy(b + blk_cfg::blk_size, &o_.blk_size, 4);
  }
  bool event_idx() const noexcept { return driver_features & feature::ring_event_idx; }

  // Takes every available request, does it, and keeps its answer until released.
  void take_requests() {
    if (!q_.enabled || !q_.size)
      return;
    const std::uint16_t avail = *reinterpret_cast<volatile std::uint16_t*>(q_.avail + 1);
    if (static_cast<std::uint16_t>(avail - q_.next_avail) > q_.size)
      violation("the available index moved back, or over a queue ahead (2.7.13)");
    while (q_.next_avail != avail) {
      const std::uint16_t head = q_.avail[2 + (q_.next_avail++ & (q_.size - 1))];
      held.push_back({head, execute(head)});
    }
    if (event_idx()) // avail_event, after the used ring's 8-byte elements: every request
      q_.used[2 + 4 * q_.size] = q_.next_avail;
  }
  void answer_held() {
    while (!held.empty())
      answer_one();
  }
  void answer_one() {
    const request r = reverse ? held.back() : held.front();
    if (reverse)
      held.pop_back();
    else
      held.pop_front();
    push_used(r.head, short_used && r.len > 0 ? r.len - 1 : r.len);
  }
  void push_used(std::uint16_t id, std::uint32_t len) noexcept {
    if (!q_.size)
      return;
    auto* ring = reinterpret_cast<std::uint32_t*>(q_.used + 2);
    const std::uint16_t i = q_.used_idx & (q_.size - 1);
    ring[2 * i] = id;
    ring[2 * i + 1] = len;
    const std::uint16_t old = q_.used_idx++;
    *reinterpret_cast<volatile std::uint16_t*>(q_.used + 1) = q_.used_idx;
    // The interrupt that a real device would raise (2.7.7, 2.7.10).
    if (event_idx() ? split_queue::need_event(
                          *reinterpret_cast<volatile std::uint16_t*>(q_.avail + 2 + q_.size),
                          q_.used_idx, old)
                    : !(*reinterpret_cast<volatile std::uint16_t*>(q_.avail) & avail_no_interrupt))
      ++interrupts;
  }
  // Does the request at `head`; returns the used length (bytes written to the driver).
  std::uint32_t execute(std::uint16_t head) {
    std::vector<desc> chain;
    for (std::uint16_t i = head, n = 0;; ++n) {
      if (i >= q_.size || n >= q_.size) {
        violation("a descriptor chain leaves the table or loops (2.7.5.1)");
        return 0;
      }
      chain.push_back(q_.desc[i]);
      if (!(q_.desc[i].flags & desc_next))
        break;
      i = q_.desc[i].next;
    }
    if (chain.size() < 2) {
      violation("a request without a header and a status (5.2.6)");
      return 0;
    }
    const desc& h = chain.front();
    const desc& st = chain.back();
    if ((h.flags & desc_write) || h.len != 16)
      violation("the request header is not a device-readable 16 bytes (5.2.6.1)");
    if (!(st.flags & desc_write) || st.len != 1)
      violation("the status is not a device-writable byte, last (5.2.6.1)");
    std::uint32_t type = 0;
    std::uint64_t sector = 0;
    std::memcpy(&type, reinterpret_cast<const void*>(h.addr), 4);
    std::memcpy(&sector, reinterpret_cast<const void*>(h.addr + 8), 8);
    auto* status_byte = reinterpret_cast<std::uint8_t*>(st.addr);
    std::uint8_t result = blk_req::ok;
    std::uint32_t written = 1;
    const std::size_t data_descs = chain.size() - 2;
    if (data_descs > o_.seg_max && (driver_features & blk_feature::seg_max))
      violation("more data segments than seg_max (5.2.6.1)");
    if (type == blk_req::flush) {
      ++flushes;
      if (!(driver_features & blk_feature::flush))
        violation("a flush without VIRTIO_BLK_F_FLUSH (5.2.6.1)");
      if (data_descs != 0)
        violation("a flush with data (5.2.6.1)");
      flushed_writes = writes;
    } else if (type == blk_req::in || type == blk_req::out) {
      std::uint64_t off = sector * 512;
      for (std::size_t k = 1; k + 1 < chain.size(); ++k) {
        const desc& d = chain[k];
        if ((type == blk_req::in) != ((d.flags & desc_write) != 0))
          violation("a data descriptor in the wrong direction for the request (5.2.6.1)");
        if ((driver_features & blk_feature::size_max) && d.len > o_.size_max)
          violation("a data segment over size_max (5.2.6.1)");
        if (d.len % 512)
          violation("a data segment that is not a multiple of 512 bytes (5.2.6.1)");
        if (off + d.len > disk.size()) {
          result = blk_req::ioerr; // QEMU answers a request past the end with IOERR
          break;
        }
        if (type == blk_req::in) {
          std::memcpy(reinterpret_cast<void*>(d.addr), disk.data() + off, d.len);
          written += d.len;
        } else if (driver_features & blk_feature::ro) {
          result = blk_req::ioerr;
          break;
        } else {
          std::memcpy(disk.data() + off, reinterpret_cast<const void*>(d.addr), d.len);
        }
        off += d.len;
      }
      ++(type == blk_req::in ? reads : writes);
    } else {
      result = blk_req::unsupp;
    }
    *status_byte = force_status >= 0 ? static_cast<std::uint8_t>(force_status) : result;
    return written;
  }

  options o_;
  std::uint8_t status_ = 0, generation_ = 0;
  queue q_{};
  std::deque<request> held;
};

} // namespace vtr::virtio::testing
