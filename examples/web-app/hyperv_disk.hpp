// The Hyper-V composition's boot disk, shared by the image (hyperv.cpp) and its simulated twin
// (sim/board_hyperv.hpp): the first unit of the first SCSI controller the host offers
// (StorVSC, decision 0203), its first blocks read and reported in the "disk" counter group
// with an FNV-1a digest of them, and flushed once with nothing written. It is only read.
//
// It is read again after the host says that disks came or went, or that this one changed, and
// when its controller had to be started again; nothing wakes the core for it meanwhile. No
// disk, one that does not answer, a flush the host refuses, and a controller the host does not
// let go of are said and counted, and the image serves all the same.
//
// A program that writes has more to do here: a write that failed or was in flight at a loss
// may have reached the disk or not, and what was not flushed before a loss must be written
// again once the disk is known to be the same one, which the driver cannot tell
// (vtr/hyperv/storvsc.hpp's header comment).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>

namespace web_app::hyperv {
// The adapter's owner and what every Hyper-V image does around it are the web host's.
using namespace vtr::web_host::hyperv_guest;

// `Memory` as in <vtr/web_host/hyperv_adapter.hpp>.
template <class Memory>
class boot_disk {
public:
  static constexpr std::size_t first_bytes = 4096; // what is read
  // Reads that failed in a row before the disk is left alone until the host says that
  // something changed.
  static constexpr unsigned tries_max = 5;

  // FNV-1a, 32 bits (mirrored in rpi_sd.hpp: change both).
  static constexpr std::uint32_t digest_of(std::span<const std::byte> bytes) noexcept {
    std::uint32_t hash = 2166136261u;
    for (const std::byte each : bytes)
      hash = (hash ^ std::to_integer<std::uint32_t>(each)) * 16777619u;
    return hash;
  }

  // All outlive the object. `vp` is this core's.
  boot_disk(vtr::exec::executor& executor, vtr::hyperv::vmbus& bus,
            vtr::hyperv::vmbus_interrupts& interrupts, std::uint32_t vp, Memory memory,
            print_fn print) noexcept
      : controller(executor, bus, interrupts), ex_(&executor), bus_(&bus), vp_(vp), source_(memory),
        print_(print), news_(executor) {}
  boot_disk(const boot_disk&) = delete;
  boot_disk& operator=(const boot_disk&) = delete;

  // Until `stop`, or until the host does not let go of the controller.
  vtr::task<void> keep(vtr::io::cancel_token stop) {
    if (!bus_->find_offer(vtr::hyperv::scsi_class))
      print_("disk: no controller offered\n");
    while (!stop.requested()) {
      const auto offer =
          co_await bus_->wait_offer(vtr::hyperv::scsi_class, 0, vtr::time::instant::max(), stop);
      if (!offer)
        co_return;
      const vtr::time::instant began = ex_->now();
      const bool up = co_await start(*offer, stop);
      if (up)
        co_await watch(stop);
      disk_.reset();
      present_ = false;
      const bool back = co_await let_go();
      if (!back)
        co_return;
      if (stop.requested())
        co_return;
      if (up) {
        ++losses_;
        print_("disk: the controller ended\n");
      }
      co_await vtr::io::pause_until(*ex_, ex_->now() + pause_.next(ex_->now() - began), stop);
    }
  }

  // For the event loop, after the controller: notices what keep() waits for.
  bool poll() noexcept {
    if (!watching_ || news_.is_set())
      return false;
    if (controller.running() && controller.bus_changes() == changes_seen_ &&
        !(disk_ && disk_->changed()))
      return false;
    news_.set();
    return true;
  }

  [[nodiscard]] bool present() const noexcept { return present_; }
  [[nodiscard]] std::uint32_t digest() const noexcept { return digest_; }
  [[nodiscard]] std::uint64_t reads() const noexcept { return reads_; }
  [[nodiscard]] std::uint64_t failures() const noexcept { return failures_; }
  [[nodiscard]] std::uint64_t losses() const noexcept { return losses_; }

  template <class Emit>
  void report(Emit&& emit) const {
    const vtr::telemetry::counter v[] = {vtr::telemetry::gauge("present", present_ ? 1 : 0),
                                         vtr::telemetry::gauge("blocks", blocks_),
                                         vtr::telemetry::gauge("digest", digest_),
                                         {"reads", reads_},
                                         {"failures", failures_},
                                         {"losses", losses_},
                                         {"unexpected", controller.stats().unexpected}};
    emit("disk", std::span<const vtr::telemetry::counter>(v));
  }

  vtr::hyperv::storvsc controller; // polled by the event loop

private:
  vtr::task<bool> start(vtr::hyperv::channel_offer offer, vtr::io::cancel_token stop) {
    if (rings_.empty())
      rings_ = source_.take(2 * ring_pages);
    if (rings_.empty()) {
      fail("no memory to share with the host");
      co_return false;
    }
    try {
      const bool up = co_await controller.start(
          offer, std::move(rings_), {.vp = vp_, .out_ring_bytes = ring_pages * page_bytes}, stop);
      co_return up;
    } catch (const vtr::failure& failed) {
      fail(failed.what());
    }
    co_return false;
  }

  // Reads the disk now and after every change, until the controller ends or `stop`.
  vtr::task<void> watch(vtr::io::cancel_token stop) {
    watching_ = true;
    unsigned tries = 0;
    retry_pause pause;
    while (!stop.requested() && controller.running()) {
      changes_seen_ = controller.bus_changes(); // before the look: a change after it counts
      news_.reset();
      const bool settled = co_await read(stop);
      if (!settled && ++tries < tries_max) {
        co_await vtr::io::pause_until(*ex_, ex_->now() + pause.next(), stop);
        continue;
      }
      if (!settled)
        disk_.reset(); // its changed() would call for a read at once
      tries = 0;
      pause = {};
      const auto heard = co_await news_.wait(stop);
      if (!heard)
        break;
      // One change is often told in several steps; and a disk that changes at every look must
      // not keep the core busy.
      co_await vtr::io::pause_until(*ex_, ex_->now() + retry_pause::first, stop);
    }
    watching_ = false;
  }

  // One look at the disk. True once there is nothing to try again: it was read, or there is
  // none.
  vtr::task<bool> read(vtr::io::cancel_token stop) {
    present_ = false;
    try {
      std::array<std::uint8_t, 8> units{};
      const auto found = co_await controller.find_disks(0, units, source_.take(1), stop);
      if (!found)
        co_return false;
      if (*found == 0) {
        disk_.reset();
        print_("disk: none\n");
        co_return true;
      }
      if (!disk_ || disk_->address().lun != units[0])
        disk_.emplace(controller, vtr::hyperv::scsi_address{.lun = units[0]});
      const bool opened = co_await disk_->open(source_.take(1), stop);
      if (!opened)
        co_return false;
      const vtr::io::block_geometry shape = disk_->geometry();
      const auto count = static_cast<std::uint32_t>(
          std::min<std::uint64_t>(first_bytes / shape.block_size, shape.block_count));
      if (count == 0) {
        fail("blocks larger than a page are not read here");
        co_return true;
      }
      const auto got = co_await disk_->read_blocks(0, count, source_.take(1), stop);
      if (!got.status) {
        if (!stop.requested())
          fail("no room for a read");
        co_return false;
      }
      ++reads_;
      present_ = true;
      blocks_ = shape.block_count;
      digest_ = digest_of(got.buffer.bytes());
      print_("disk: unit %u, %llu blocks of %u bytes, the first %u read, digest %08x\n", units[0],
             static_cast<unsigned long long>(blocks_), shape.block_size, count, digest_);
    } catch (const vtr::failure& failed) {
      fail(failed.what());
      co_return false;
    }
    if (!std::exchange(flushed_, true))
      co_await flush();
    co_return true;
  }

  vtr::task<void> flush() {
    try {
      const auto flushed = co_await disk_->flush();
      if (!flushed)
        fail("no room for a flush");
    } catch (const vtr::failure& failed) {
      ++failures_;
      print_("disk: the host refuses a flush: %s\n", failed.what());
    }
  }

  // False if the host keeps the channel.
  vtr::task<bool> let_go() {
    try {
      rings_ = co_await controller.stop();
      co_return true;
    } catch (const vtr::failure& failed) {
      ++failures_;
      print_("disk: the host does not let go of the controller: %s; no disk from here on\n",
             failed.what());
    }
    co_return false;
  }

  void fail(const char* why) noexcept {
    ++failures_;
    print_("disk: %s\n", why);
  }

  vtr::exec::executor* ex_;
  vtr::hyperv::vmbus* bus_;
  std::uint32_t vp_;
  [[no_unique_address]] Memory source_;
  print_fn print_;
  vtr::lease rings_; // while the controller is stopped
  std::optional<vtr::hyperv::storvsc_disk> disk_;
  vtr::sync::event news_; // set by poll()
  std::uint64_t changes_seen_ = 0;
  bool watching_ = false;
  bool present_ = false, flushed_ = false;
  retry_pause pause_;
  std::uint64_t blocks_ = 0, reads_ = 0, failures_ = 0, losses_ = 0;
  std::uint32_t digest_ = 0;
};

} // namespace web_app::hyperv
