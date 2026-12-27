// A virtual machine's disk whose every request ends (decision 0246): virtio::blk_device (blk.hpp)
// with a time limit, for a program that must not wait for ever for a disk that hangs.
//
//   virtio::timed_disk<virtio::pci_transport, dma_type, exec::executor> disk(time);
//   disk.init(registers, dma, rings, {.vector = 0});      // 30 s for each request
//   exec::run(time, work(disk), idle, interrupts, disk);
//
// A request that was out for longer than the limit costs all of them: the disk is switched off,
// so that it writes to no buffer any more, and each request that is out ends with timed_out, also
// those that the disk would have answered. The limit is for a disk that is lost, and not for a
// request that is late: a busy machine can keep a healthy disk waiting for seconds.
//
// While requests are out the disk's status is read once a second. One that has given up
// (DEVICE_NEEDS_RESET), or that left the bus, ends them with io_failure. A disk without work is
// not asked: its next request notices.
//
// Later requests end with closed, until init() starts it again. If the disk does not even stop
// when it is told to, that is a panic, as with blk_device: it may still write into the buffers.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/time/time.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/transport.hpp>

namespace vtr::virtio {

namespace detail {

// What blk_device tells of each request: when it was sent. `Account` is unwatched, or keeps count
// of the writes and chooses the failures (detail/disk_impl.hpp).
template <class Disk, io::timer_service Time, std::size_t QueueDepth, class Account>
struct request_times {
  static constexpr bool watches = true;
  using owner = Disk;
  using account_type = Account;
  using failures = typename Account::failures;

  [[no_unique_address]] Account account{};
  Time* timers = nullptr;
  time::duration limit{};
  time::instant look_at{}; // the next look at the disk, while a request is out
  std::array<time::instant, QueueDepth> sent{};

  // How often a disk that has requests is asked whether it is still well.
  static constexpr time::duration status_period = time::seconds(1);

  void submitted(std::uint16_t triple, bool alone) noexcept {
    sent[triple] = timers->now();
    if (alone)
      look_at = sent[triple] + std::min(limit, status_period);
  }
};

} // namespace detail

// The disk (above): an io::block_device and an event source. `Time` is an exec::executor, or
// another io::timer_service, which outlives it.
template <wide_config_transport Registers, machine::dma_domain Dma, io::timer_service Time,
          std::size_t QueueDepth = 32, class Account = unwatched>
class timed_disk {
  using watch_type = detail::request_times<timed_disk, Time, QueueDepth, Account>;

public:
  using device_type = blk_device<Registers, Dma, QueueDepth, watch_type>;
  static constexpr bool medium_stays = device_type::medium_stays;
  // How long the processor may sleep while a disk without an interrupt has requests.
  static constexpr time::duration poll_period = time::microseconds(10);

  explicit timed_disk(Time& time) noexcept { device_.watch_.timers = &time; }
  timed_disk(const timed_disk&) = delete;
  timed_disk& operator=(const timed_disk&) = delete;

  static constexpr std::size_t memory_needed(std::uint16_t queue_size) noexcept {
    return device_type::memory_needed(queue_size);
  }

  // blk_device::init(), and how long a request may take: more than 0, a day at most, or it panics.
  // With a `vector` in `how` the disk's interrupt wakes the processor; without one the disk is
  // polled while requests are out.
  std::expected<void, blk_init_error> init(Registers& registers, Dma& dma,
                                           std::span<std::byte> memory, const blk_config& how = {},
                                           time::duration time_limit = time::seconds(30)) noexcept {
    VTR_ASSERT(time_limit > time::duration{} && time_limit <= time::seconds(24 * 3600));
    device_.watch_.limit = time_limit;
    polled_ = how.vector == no_vector;
    return device_.init(registers, dma, memory, how);
  }

  // --- an io::block_device: blk_device's failures and values ---
  // A request also throws `io_failure` with timed_out at the limit.
  [[nodiscard]] io::block_geometry geometry() const noexcept { return device_.geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   io::cancel_token stop = {}) noexcept {
    return device_.read_blocks(lba, count, std::move(buffer), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) noexcept {
    return device_.write_blocks(lba, std::move(data), stop, how);
  }
  auto flush(io::cancel_token stop = {}) noexcept { return device_.flush(stop); }

  // --- an event source, for exec::run ---
  bool poll() noexcept {
    const bool any = device_.poll();
    if (!busy())
      return any;
    auto& watch = device_.watch_;
    const time::instant now = watch.timers->now();
    if (now < watch.look_at)
      return any;
    if (device_.check_device())
      return true;
    const time::instant limit = first_sent() + watch.limit;
    if (now >= limit) {
      device_.stop(io::error::timed_out);
      return true;
    }
    watch.look_at = std::min(now + watch_type::status_period, limit);
    return any;
  }
  // When poll() has something to do though no interrupt came; instant::max() without requests.
  [[nodiscard]] time::instant next_deadline() noexcept {
    if (!busy())
      return time::instant::max();
    return polled_ ? device_.watch_.timers->now() + poll_period : device_.watch_.look_at;
  }

  // Reads the disk's status now, also when it has no requests: one that has given up or left the
  // bus is switched off. True if that happened.
  bool check() noexcept { return device_.check_device(); }

  // Switches the disk off, as blk_device::shutdown(): requests in flight end with closed.
  void shutdown() noexcept { device_.shutdown(); }
  [[nodiscard]] bool running() const noexcept { return device_.running(); }
  // The driver, for its counts.
  [[nodiscard]] const device_type& facts() const noexcept { return device_; }

private:
  // It runs, and a request is out.
  [[nodiscard]] bool busy() const noexcept {
    return device_.running_ && device_.free_count_ != device_.triples_;
  }
  // When the request that is out for longest was sent. For a busy disk.
  [[nodiscard]] time::instant first_sent() const noexcept {
    time::instant first = time::instant::max();
    for (std::size_t triple = 0; triple < device_.triples_; ++triple)
      if (device_.in_use_[triple])
        first = std::min(first, device_.watch_.sent[triple]);
    return first;
  }

  bool polled_ = true;
  device_type device_;
};

} // namespace vtr::virtio
