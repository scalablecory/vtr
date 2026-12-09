// virtio-net driver, one queue pair (VIRTIO 1.2 section 5.1), generic over a transport and
// a DMA mapper. Satisfies io::packet_device and is an io::event_source: poll() reclaims
// transmitted buffers and completes the waiting receive. Interrupts only need to wake the
// core; the run loop then polls.
//
// Buffers: every descriptor chain is two descriptors, a 12-byte virtio_net_hdr from the
// driver's DMA area and the frame lease, so frames need no headroom. Receive buffers come
// from the rx pool at init; receive(lease) completes with a filled buffer and posts the
// caller's (empty) lease in its place, so receiving is zero-copy and the ring stays full
// (a caller lease smaller than a full frame is filled by copying instead).
//
// Lifetime: the driver owns every posted lease until the device returns it in the used
// ring, or until shutdown(), which resets the device (stopping DMA) before releasing them.
// Used entries naming a slot that is not in flight are counted and ignored.
//
// Negotiated when offered and enabled in net_config (each has a software path kept):
// VIRTIO_F_RING_EVENT_IDX (notification and interrupt suppression by ring index),
// VIRTIO_NET_F_CSUM (IPv4 TCP/UDP frames go out with NEEDS_CSUM; the stack then writes
// only the pseudo-header sum, see capabilities()), VIRTIO_NET_F_GUEST_CSUM (received
// frames marked DATA_VALID or NEEDS_CSUM skip the stack's L4 check, see rx_checksum_ok()),
// VIRTIO_NET_F_STATUS (link state through link_changed(), with an optional config-change
// interrupt vector).
#pragma once

#include <bit>
#include <coroutine>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio {

inline constexpr std::uint32_t net_hdr_size = 12;
inline constexpr std::uint32_t max_frame = 1514;
inline constexpr std::uint16_t max_queue = 256;
inline constexpr unsigned config_read_attempts = 100; // reads of the MAC before giving up

struct net_config {
  std::uint16_t queue_size = 256;          // per queue, power of two, <= max_queue
  std::uint16_t rx_vector = 0;             // MSI-X entry for receive interrupts
  std::uint16_t tx_vector = no_vector;     // transmit completions are reclaimed by polling
  std::uint16_t config_vector = no_vector; // MSI-X entry for link-state changes
  bool event_idx = true;                   // negotiate VIRTIO_F_RING_EVENT_IDX if offered
  bool checksum_offload = true;            // negotiate CSUM and GUEST_CSUM if offered
};

struct net_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0, tx_full = 0, rx_copied = 0, rx_short = 0,
                bad_used = 0, notifications = 0, tx_csum_offloaded = 0, rx_csum_valid = 0,
                rx_csum_partial = 0, link_changes = 0,
                rx_too_long = 0, // frames dropped: larger than a too-small caller buffer
      needs_reset = 0;           // the device set DEVICE_NEEDS_RESET and was stopped
};

// virtio_net_hdr fields (VIRTIO 1.2 5.1.6).
namespace net_hdr {
inline constexpr std::uint8_t needs_csum = 1, data_valid = 2;
inline constexpr std::size_t flags = 0, csum_start = 6, csum_offset = 8;
} // namespace net_hdr
inline constexpr std::uint16_t net_s_link_up = 1;

enum class init_error : std::uint8_t {
  no_version_1,
  features_rejected,
  queue_unavailable,
  no_memory,
  no_buffers,
  vector_rejected, // an MSI-X vector the device did not take
  reset_timeout,   // the device did not finish resetting before initialization
  config_unstable  // the configuration generation kept changing while the MAC was read
};

template <transport T, machine::dma_mapper Dma>
class net_device {
  // The driver does no cache maintenance around transfers (virtio devices are coherent
  // with the CPU on every machine vtr runs on, decision 0018).
  static_assert(Dma::coherent, "virtio::net_device needs a cache-coherent DMA mapper");

public:
  net_device() noexcept = default;
  net_device(const net_device&) = delete;
  net_device& operator=(const net_device&) = delete;
  ~net_device() { shutdown(); }

  static constexpr std::size_t memory_needed(std::uint16_t qsize) noexcept {
    return 2 * split_queue::bytes_needed(qsize) + 2 * (std::size_t{qsize} / 2) * 16;
  }

  // Initializes the device (VIRTIO 1.2 section 3.1.1). `mem` is DMA memory of at least
  // memory_needed(cfg.queue_size) bytes, 64-byte aligned; `rx_pool` supplies the initial
  // receive buffers (capacity >= 1514).
  std::expected<void, init_error> init(T& t, Dma& dma, std::span<std::byte> mem,
                                       buffer_pool& rx_pool, const net_config& cfg) noexcept {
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
    features_ = offered & wanted;
    t.set_driver_features(features_);
    t.set_status(status::acknowledge | status::driver | status::features_ok);
    if (!(t.status() & status::features_ok))
      return fail(init_error::features_rejected);

    // A power of two (4.1.4.3.2), at most what both queues allow.
    std::uint16_t n = std::bit_floor(cfg.queue_size > max_queue ? max_queue : cfg.queue_size);
    for (std::uint16_t q = 0; q < 2; ++q) {
      const std::uint16_t m = t.queue_max(q);
      if (m == 0)
        return fail(init_error::queue_unavailable);
      while (n > m)
        n = static_cast<std::uint16_t>(n / 2);
    }
    if (n < 2 || mem.size() < memory_needed(n))
      return fail(init_error::no_memory);
    slots_ = static_cast<std::uint16_t>(n / 2);
    const std::size_t qbytes = split_queue::bytes_needed(n);
    rx_.init(mem.subspan(0, qbytes), n);
    tx_.init(mem.subspan(qbytes, qbytes), n);
    rx_.use_event_idx(features_ & feature::ring_event_idx);
    tx_.use_event_idx(features_ & feature::ring_event_idx);
    rx_.set_interrupts(true);
    hdrs_ = mem.data() + 2 * qbytes; // rx headers, then tx headers, 16 bytes apart
    std::memset(hdrs_, 0, std::size_t{slots_} * 32);
    tx_.set_interrupts(cfg.tx_vector != no_vector);
    if (!setup(t, 0, rx_, cfg.rx_vector) || !setup(t, 1, tx_, cfg.tx_vector) ||
        !t.set_config_vector((features_ & feature::net_status) ? cfg.config_vector : no_vector))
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

    tx_free_count_ = 0;
    for (std::uint16_t s = 0; s < slots_; ++s) {
      tx_free_[tx_free_count_++] = s;
      vtr::lease l = rx_pool.try_acquire();
      if (l.empty() || l.capacity() < max_frame)
        return fail(init_error::no_buffers);
      post_rx(s, std::move(l));
    }
    t.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
    kick(rx_, 0);
    ready_ = true;
    link_up_ = read_link();
    return {};
  }
  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] std::uint64_t features() const noexcept { return features_; }

  // Link state (carrier). Without VIRTIO_NET_F_STATUS the link is always up.
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // Reads the link state (call on a config-change interrupt, or periodically); returns the
  // new state if it changed since the last call.
  //
  // A device that set DEVICE_NEEDS_RESET (VIRTIO 1.2 2.1.2: it hit an error it cannot
  // recover from) is reset and stops: its buffers are released after the reset, the link
  // reads down from then on (reported here if it was up), a waiting receive fails with
  // error::closed at the next poll, and stats().needs_reset counts it. ready() is then
  // false; initializing it again is the composition's choice.
  std::optional<bool> link_changed() noexcept {
    if (!ready_)
      return std::nullopt;
    if (t_->status() & status::needs_reset) {
      ++stats_.needs_reset;
      shutdown();
      if (!std::exchange(link_up_, false))
        return std::nullopt;
      ++stats_.link_changes;
      return false;
    }
    const bool up = read_link();
    if (up == link_up_)
      return std::nullopt;
    link_up_ = up;
    ++stats_.link_changes;
    return up;
  }
  // Whether the device vouched for the TCP/UDP checksum of the frame the last receive
  // completed with (GUEST_CSUM: DATA_VALID, or NEEDS_CSUM for a host-local frame whose
  // checksum was never computed). net::receive_loop passes it to stack::input.
  [[nodiscard]] bool rx_checksum_ok() const noexcept { return last_rx_csum_ok_; }

  // Resets the device, then releases every in-flight buffer; a waiting receive fails with
  // error::closed at the next poll.
  void shutdown() noexcept {
    if (!t_)
      return;
    reset_or_panic();
    for (std::uint16_t s = 0; s < slots_; ++s) {
      release(rx_lease_[s]);
      release(tx_lease_[s]);
    }
    ready_ = false;
    t_ = nullptr;
  }

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
    return {this, std::move(l), tok};
  }

  io::result<void> try_transmit(vtr::lease l) noexcept {
    if (!ready_)
      return std::unexpected(io::error::closed);
    reclaim_tx();
    if (l.size() > max_frame || l.size() == 0)
      return std::unexpected(io::error::message_too_long);
    if (tx_free_count_ == 0) {
      ++stats_.tx_full;
      return std::unexpected(io::error::no_buffer_space);
    }
    const std::uint16_t s = tx_free_[--tx_free_count_];
    std::byte* hdr = hdrs_ + (std::size_t{slots_} + s) * 16;
    std::memset(hdr, 0, net_hdr_size);
    if (features_ & feature::net_csum)
      mark_checksum(hdr, l.bytes());
    const auto head = static_cast<std::uint16_t>(2 * s);
    desc& d0 = tx_.descriptor(head);
    d0 = {Dma::address_of(hdr), net_hdr_size, desc_next, static_cast<std::uint16_t>(head + 1)};
    desc& d1 = tx_.descriptor(static_cast<std::uint16_t>(head + 1));
    d1 = {dma_->map(l).value, l.size(), 0, 0};
    tx_lease_[s] = std::move(l);
    tx_.publish(head);
    kick(tx_, 1);
    ++stats_.tx_frames;
    return {};
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    io::packet_capabilities c;
    c.tx_checksum_offload = (features_ & feature::net_csum) != 0;
    return c;
  }

  // --- event_source ----------------------------------------------------------------------
  bool poll() noexcept {
    bool progress = ready_ && reclaim_tx(); // after shutdown the rings are not ours to read
    if (waiter_ && (waiter_->canceled_ || !ready_ || rx_.has_used())) {
      receive_awaiter* w = std::exchange(waiter_, nullptr);
      w->reg_.unregister();
      if (!w->canceled_ && ready_)
        w->result_ = take_rx(std::move(w->l_));
      else if (!w->canceled_) // stopped: the caller gets its lease back with the error
        w->result_ = {std::unexpected(io::error::closed), std::move(w->l_)};
      w->done_ = true;
      w->h_.resume();
      progress = true;
    }
    return progress;
  }

  [[nodiscard]] const net_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint16_t queue_size() const noexcept { return rx_.size(); }

  class receive_awaiter {
  public:
    receive_awaiter(net_device* d, vtr::lease l, io::cancel_token t) noexcept
        : d_(d), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter() {
      if (d_->waiter_ == this)
        d_->waiter_ = nullptr;
    }
    bool await_ready() noexcept {
      if (t_.requested()) {
        canceled_ = true;
        return true;
      }
      if (!d_->ready_)
        return true;
      if (d_->waiter_ == nullptr && d_->rx_.has_used()) {
        result_ = d_->take_rx(std::move(l_));
        done_ = true;
        return true;
      }
      return false;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      h_ = h;
      d_->waiter_ = this; // one receive at a time
      reg_.self = this;
      t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
        // Completed at the next poll(); cancellation callbacks never resume.
        static_cast<hook*>(r)->self->canceled_ = true;
      });
    }
    io::completion<std::size_t> await_resume() noexcept {
      if (done_ && !canceled_)
        return std::move(result_);
      return {std::unexpected(canceled_ ? io::error::canceled : io::error::closed), std::move(l_)};
    }

  private:
    friend class net_device;
    struct hook : io::cancel_registration {
      receive_awaiter* self = nullptr;
    };
    net_device* d_;
    vtr::lease l_;
    io::cancel_token t_;
    hook reg_;
    std::coroutine_handle<> h_{};
    io::completion<std::size_t> result_{std::unexpected(io::error::closed), {}};
    bool done_ = false;
    bool canceled_ = false;
  };

private:
  // A device that does not reset may still DMA into the buffers it holds, so they cannot be
  // released: that is fatal rather than a quiet use-after-free.
  void reset_or_panic() noexcept {
    if (!t_->reset())
      panic("virtio: the device did not reset; its buffers cannot be released");
  }
  std::unexpected<init_error> fail(init_error e) noexcept {
    reset_or_panic(); // stop any DMA before buffers are released
    t_->set_status(status::failed);
    for (std::uint16_t s = 0; s < slots_; ++s)
      release(rx_lease_[s]);
    t_ = nullptr;
    return std::unexpected(e);
  }
  // A lease the device no longer holds: its mapping ends (an IOMMU entry or a bounce
  // buffer, per transfer), then it goes back to its pool. Every mapped lease leaves the
  // device through here or through unmap() before it is handed on.
  void release(vtr::lease& l) noexcept {
    if (l.empty())
      return;
    dma_->unmap(l);
    l.reset();
  }
  bool setup(T& t, std::uint16_t q, split_queue& vq, std::uint16_t vector) noexcept {
    const bool ok =
        t.setup_queue(q, vq.size(), Dma::address_of(vq.desc_area()),
                      Dma::address_of(vq.avail_area()), Dma::address_of(vq.used_area()), vector);
    t.enable_queue(q);
    return ok;
  }
  void kick(split_queue& vq, std::uint16_t q) noexcept {
    if (vq.needs_notify()) {
      t_->notify(q);
      ++stats_.notifications;
    }
  }
  void post_rx(std::uint16_t s, vtr::lease l) noexcept {
    l.clear();
    std::byte* hdr = hdrs_ + std::size_t{s} * 16;
    const auto head = static_cast<std::uint16_t>(2 * s);
    rx_.descriptor(head) = {Dma::address_of(hdr), net_hdr_size,
                            static_cast<std::uint16_t>(desc_next | desc_write),
                            static_cast<std::uint16_t>(head + 1)};
    rx_.descriptor(static_cast<std::uint16_t>(head + 1)) = {dma_->map(l).value, l.tailroom(),
                                                            desc_write, 0};
    rx_lease_[s] = std::move(l);
    rx_.publish(head);
  }
  // Valid used entry -> slot, or -1.
  int slot_of(const used_elem& e, const vtr::lease* leases) noexcept {
    if ((e.id & 1) || e.id >= 2u * slots_ || leases[e.id / 2].empty()) {
      ++stats_.bad_used;
      return -1;
    }
    return static_cast<int>(e.id / 2);
  }
  bool read_link() const noexcept {
    if (!(features_ & feature::net_status))
      return true;
    return (t_->config16(6) & net_s_link_up) != 0; // le16 status after the MAC
  }
  // Asks the device to complete the TCP or UDP checksum of an IPv4 frame (the stack wrote
  // the pseudo-header sum when capabilities() said tx_checksum_offload). Other frames,
  // fragments included, carry complete checksums and are left alone.
  void mark_checksum(std::byte* hdr, std::span<const std::byte> f) noexcept {
    if (f.size() < 34 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00})
      return;
    const auto vihl = std::to_integer<std::uint8_t>(f[14]);
    const std::size_t ihl = std::size_t{vihl & 0xfu} * 4;
    if ((vihl >> 4) != 4 || ihl < 20 || f.size() < 14 + ihl + 8)
      return;
    if ((std::to_integer<std::uint8_t>(f[20]) & 0x3f) || f[21] != std::byte{0}) // MF or offset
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
  bool reclaim_tx() noexcept {
    bool any = false;
    while (tx_.has_used()) {
      const int s = slot_of(tx_.pop_used(), tx_lease_);
      if (s < 0)
        continue;
      release(tx_lease_[s]);
      tx_free_[tx_free_count_++] = static_cast<std::uint16_t>(s);
      any = true;
    }
    return any;
  }
  // Pops one used receive entry (the caller checked has_used()); `fresh` replaces it.
  io::completion<std::size_t> take_rx(vtr::lease fresh) noexcept {
    for (;;) {
      if (!rx_.has_used())
        return {std::unexpected(io::error::io_failure), std::move(fresh)};
      const used_elem e = rx_.pop_used();
      const int s = slot_of(e, rx_lease_);
      if (s < 0)
        continue;
      vtr::lease filled = std::move(rx_lease_[s]);
      dma_->unmap(filled); // the device is done with it (post_rx maps it again if reposted)
      const std::uint32_t len = e.len >= net_hdr_size ? e.len - net_hdr_size : 0;
      if (len == 0 || len > filled.tailroom()) {
        ++stats_.rx_short;
        post_rx(static_cast<std::uint16_t>(s), std::move(filled));
        kick(rx_, 0);
        continue;
      }
      filled.commit(len);
      ++stats_.rx_frames;
      last_rx_csum_ok_ = false;
      if (features_ & feature::net_guest_csum) {
        const auto fl =
            std::to_integer<std::uint8_t>(hdrs_[std::size_t{static_cast<unsigned>(s)} * 16]);
        if (fl & net_hdr::data_valid) {
          last_rx_csum_ok_ = true;
          ++stats_.rx_csum_valid;
        } else if (fl & net_hdr::needs_csum) {
          last_rx_csum_ok_ = true;
          ++stats_.rx_csum_partial;
        }
      }
      if (fresh.capacity() >= max_frame) {
        post_rx(static_cast<std::uint16_t>(s), std::move(fresh));
        kick(rx_, 0);
        return {len, std::move(filled)};
      }
      // Too small to post: copy into the caller's buffer and repost ours. A frame that does
      // not fit is dropped and reported, never cut short and passed on as whole.
      if (len > fresh.tailroom()) {
        ++stats_.rx_too_long;
        post_rx(static_cast<std::uint16_t>(s), std::move(filled));
        kick(rx_, 0);
        return {std::unexpected(io::error::message_too_long), std::move(fresh)};
      }
      ++stats_.rx_copied;
      std::memcpy(fresh.append(len).data(), filled.bytes().data(), len);
      post_rx(static_cast<std::uint16_t>(s), std::move(filled));
      kick(rx_, 0);
      return {len, std::move(fresh)};
    }
  }

  T* t_ = nullptr;
  Dma* dma_ = nullptr;
  split_queue rx_, tx_;
  std::byte* hdrs_ = nullptr;
  std::uint16_t slots_ = 0;
  vtr::lease rx_lease_[max_queue / 2];
  vtr::lease tx_lease_[max_queue / 2];
  std::uint16_t tx_free_[max_queue / 2]{};
  std::uint16_t tx_free_count_ = 0;
  receive_awaiter* waiter_ = nullptr;
  std::uint64_t features_ = 0;
  io::mac_address mac_{};
  net_stats stats_{};
  bool ready_ = false;
  bool link_up_ = true;
  bool last_rx_csum_ok_ = false;
};

} // namespace vtr::virtio
