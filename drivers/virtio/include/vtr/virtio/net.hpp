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
#pragma once

#include <coroutine>
#include <cstring>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio {

inline constexpr std::uint32_t net_hdr_size = 12;
inline constexpr std::uint32_t max_frame = 1514;
inline constexpr std::uint16_t max_queue = 256;

struct net_config {
  std::uint16_t queue_size = 256;      // per queue, power of two, <= max_queue
  std::uint16_t rx_vector = 0;         // MSI-X entry for receive interrupts
  std::uint16_t tx_vector = no_vector; // transmit completions are reclaimed by polling
};

struct net_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0, tx_full = 0, rx_copied = 0, rx_short = 0,
                bad_used = 0, notifications = 0;
};

enum class init_error : std::uint8_t {
  no_version_1,
  features_rejected,
  queue_unavailable,
  no_memory,
  no_buffers
};

template <transport T, class Dma>
class net_device {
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
    t_ = &t;
    dma_ = &dma;
    t.reset();
    t.set_status(status::acknowledge);
    t.set_status(status::acknowledge | status::driver);
    const std::uint64_t offered = t.device_features();
    if (!(offered & feature::version_1))
      return fail(init_error::no_version_1);
    features_ = offered & (feature::version_1 | feature::net_mac);
    t.set_driver_features(features_);
    t.set_status(status::acknowledge | status::driver | status::features_ok);
    if (!(t.status() & status::features_ok))
      return fail(init_error::features_rejected);

    std::uint16_t n = cfg.queue_size > max_queue ? max_queue : cfg.queue_size;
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
    hdrs_ = mem.data() + 2 * qbytes; // rx headers, then tx headers, 16 bytes apart
    std::memset(hdrs_, 0, std::size_t{slots_} * 32);
    tx_.set_interrupts(cfg.tx_vector != no_vector);
    setup(t, 0, rx_, cfg.rx_vector);
    setup(t, 1, tx_, cfg.tx_vector);
    t.set_config_vector(no_vector);

    if (features_ & feature::net_mac)
      for (std::uint16_t i = 0; i < 6; ++i)
        mac_.bytes[i] = t.config8(i);
    else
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
    return {};
  }
  [[nodiscard]] bool ready() const noexcept { return ready_; }

  // Resets the device, then releases every in-flight buffer; a waiting receive fails with
  // error::closed at the next poll.
  void shutdown() noexcept {
    if (!t_)
      return;
    t_->reset();
    for (std::uint16_t s = 0; s < slots_; ++s) {
      rx_lease_[s].reset();
      tx_lease_[s].reset();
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
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }

  // --- event_source ----------------------------------------------------------------------
  bool poll() noexcept {
    bool progress = reclaim_tx();
    if (waiter_ && (waiter_->canceled_ || !ready_ || rx_.has_used())) {
      receive_awaiter* w = std::exchange(waiter_, nullptr);
      w->reg_.unregister();
      if (!w->canceled_ && ready_)
        w->result_ = take_rx(std::move(w->l_));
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
  std::unexpected<init_error> fail(init_error e) noexcept {
    t_->reset(); // stop any DMA before buffers are released
    t_->set_status(status::failed);
    for (std::uint16_t s = 0; s < slots_; ++s)
      rx_lease_[s].reset();
    t_ = nullptr;
    return std::unexpected(e);
  }
  void setup(T& t, std::uint16_t q, split_queue& vq, std::uint16_t vector) noexcept {
    t.setup_queue(q, vq.size(), Dma::address_of(vq.desc_area()), Dma::address_of(vq.avail_area()),
                  Dma::address_of(vq.used_area()), vector);
    t.enable_queue(q);
  }
  void kick(split_queue& vq, std::uint16_t q) noexcept {
    if (!vq.notify_suppressed()) {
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
  bool reclaim_tx() noexcept {
    bool any = false;
    while (tx_.has_used()) {
      const int s = slot_of(tx_.pop_used(), tx_lease_);
      if (s < 0)
        continue;
      tx_lease_[s].reset();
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
      const std::uint32_t len = e.len >= net_hdr_size ? e.len - net_hdr_size : 0;
      if (len == 0 || len > filled.tailroom()) {
        ++stats_.rx_short;
        post_rx(static_cast<std::uint16_t>(s), std::move(filled));
        kick(rx_, 0);
        continue;
      }
      filled.commit(len);
      ++stats_.rx_frames;
      if (fresh.capacity() >= max_frame) {
        post_rx(static_cast<std::uint16_t>(s), std::move(fresh));
        kick(rx_, 0);
        return {len, std::move(filled)};
      }
      // Too small to post: copy into the caller's buffer and repost ours.
      ++stats_.rx_copied;
      const std::uint32_t n = len < fresh.tailroom() ? len : fresh.tailroom();
      std::memcpy(fresh.append(n).data(), filled.bytes().data(), n);
      post_rx(static_cast<std::uint16_t>(s), std::move(filled));
      kick(rx_, 0);
      return {n, std::move(fresh)};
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
};

} // namespace vtr::virtio
