// A Hyper-V image's network adapter, shared by the images that use one (the M1 application's
// hyperv.cpp, the web host's found_nic.hpp) and by their simulated twins: NetVSC (hal/hyperv,
// decision 0202) started, and started again whenever the host ends it. A silent host, a HALT,
// a broken ring and an adapter taken away all end the device: it is stopped, which gets back
// the memory that the host lets go of, and the adapter offered then is started, each cause
// said on the console and counted.
//
// Two ends it cannot recover from, which keep() returns: the host does not let go of a
// channel that it still offers, so its memory and the device are lost; and the adapter that
// came back has another address than the one the stack was built with. Decision 0207 says what
// an image does then (hyperv_boot.hpp's reset_after).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/device.hpp>
#include <vtr/telemetry/counters.hpp>

namespace vtr::web_host::hyperv_guest {

using print_fn = void (*)(const char* fmt, ...) noexcept;

inline constexpr std::size_t page_bytes = 4096;
// Each ring of a channel, its header page included.
inline constexpr std::size_t ring_pages = 64;

// The pause before something is tried again: 1 s, doubled each time up to 60 s. Something
// that worked for longer than that starts over, at once.
class retry_pause {
public:
  static constexpr vtr::time::duration first = vtr::time::seconds(1),
                                       longest = vtr::time::seconds(60);
  // `worked`: for how long it had, zero if it never did.
  vtr::time::duration next(vtr::time::duration worked = {}) noexcept {
    if (worked.ns >= longest.ns) {
      pause_ = first;
      return {};
    }
    const vtr::time::duration now = pause_;
    pause_ = vtr::time::duration{std::min(pause_.ns * 2, longest.ns)};
    return now;
  }

private:
  vtr::time::duration pause_ = first;
};

// How an attempt, or the adapter's service, ended.
enum class adapter_end : std::uint8_t {
  started,       // start(): frames go
  canceled,      // the adapter is stopped, its memory back
  channel_kept,  // the host did not let go of the channel
  other_address, // the adapter is stopped; it has another address than the stack
};

// How much memory carries an adapter's frames. The adapter's own records are as many as that
// memory can need (netvsc_slots::most).
struct adapter_config {
  std::size_t ring_pages = hyperv_guest::ring_pages; // of each of the two, header page included
  std::size_t receive_pages = 256; // the host makes a part of about 2 KiB for each frame
  // The adapter panics on what this refuses: less than the driver works with, or more than the
  // host takes.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_pages >= 2 && ring_pages <= vtr::hyperv::gpadl_pages_max / 2 &&
           receive_pages >= 1 &&
           receive_pages <= vtr::hyperv::netvsc_receive_buffer_max / page_bytes;
  }
};

// `Memory` gives whole pages to share with the host, and for the adapter's records: `lease
// take(std::size_t pages) noexcept`, page aligned, empty when there are none. A copy is kept.
template <class Memory>
class adapter {
public:
  // All outlive the object. `vp` is this core's.
  adapter(vtr::exec::executor& executor, vtr::hyperv::vmbus& bus,
          vtr::hyperv::vmbus_interrupts& interrupts, std::uint32_t vp, Memory memory,
          print_fn print, adapter_config config = {}) noexcept
      : nic(executor, bus, interrupts), ex_(&executor), bus_(&bus), vp_(vp), source_(memory),
        print_(print), config_(config) {
    VTR_ASSERT(config.valid());
  }
  adapter(const adapter&) = delete;
  adapter& operator=(const adapter&) = delete;

  // Starts the first adapter offered, however long that takes. Never other_address.
  vtr::task<adapter_end> start(vtr::io::cancel_token stop) {
    while (!stop.requested()) {
      const auto offer =
          co_await bus_->wait_offer(vtr::hyperv::network_class, 0, vtr::time::instant::max(), stop);
      if (!offer)
        break;
      if (!fill_memory()) {
        ++no_memory_;
        print_("network: no memory to share with the host\n");
      } else {
        const bool up = co_await attempt(*offer, stop);
        if (up)
          co_return adapter_end::started;
        const bool back = co_await let_go();
        if (!back)
          co_return adapter_end::channel_kept;
      }
      co_await vtr::io::pause_until(*ex_, ex_->now() + pause_.next(), stop);
    }
    co_return adapter_end::canceled;
  }

  // Feeds `stack`, attached to `nic` and built with its address, from the started adapter,
  // and starts it again whenever it ends.
  vtr::task<adapter_end> keep(vtr::net::stack& stack, vtr::buffer_pool& rx_pool,
                              vtr::io::cancel_token stop) {
    const vtr::io::mac_address address = nic.mac();
    for (;;) {
      co_await receive(stack, rx_pool, stop);
      const bool asked = stop.requested();
      if (!asked)
        say_loss();
      const bool back = co_await let_go();
      if (!back)
        co_return adapter_end::channel_kept;
      if (asked)
        co_return adapter_end::canceled;
      co_await vtr::io::pause_until(*ex_, ex_->now() + pause_.next(ex_->now() - started_), stop);
      const adapter_end again = co_await start(stop);
      if (again != adapter_end::started)
        co_return again;
      if (nic.mac() != address) {
        print_("network: the adapter came back with another address\n");
        const bool stopped = co_await let_go();
        co_return stopped ? adapter_end::other_address : adapter_end::channel_kept;
      }
      ++recoveries_;
    }
  }

  // Says so if the bus dropped offers since the last call: an adapter may be behind one.
  void say_dropped_offers() noexcept {
    const std::uint64_t dropped = bus_->offers_dropped();
    if (dropped == offers_dropped_)
      return;
    offers_dropped_ = dropped;
    print_("vmbus: no memory for the host's offers: %llu dropped\n",
           static_cast<unsigned long long>(dropped));
  }

  // For the event loop, after the device: takes the receive loop off a device that ended.
  bool poll() noexcept {
    say_dropped_offers();
    if (receiving_ == nullptr || nic.running())
      return false;
    std::exchange(receiving_, nullptr)->request_cancel();
    return true;
  }

  // Whether the stack has a link: a running device on a connected switch port.
  [[nodiscard]] bool link_up() const noexcept { return nic.link_up(); }
  [[nodiscard]] std::uint64_t losses() const noexcept { return losses_; }
  [[nodiscard]] std::uint64_t recoveries() const noexcept { return recoveries_; }
  [[nodiscard]] std::uint64_t failed_starts() const noexcept { return failed_starts_; }

  template <class Emit>
  void report(Emit&& emit) const {
    const auto& s = nic.stats();
    const vtr::telemetry::counter v[] = {{"rx_frames", s.received},
                                         {"tx_frames", s.sent},
                                         {"receive_dropped", s.receive_dropped},
                                         {"receive_too_long", s.receive_too_long},
                                         {"receive_malformed", s.receive_malformed},
                                         {"send_full", s.send_full},
                                         {"send_failed", s.send_failed},
                                         {"unexpected", s.unexpected},
                                         {"called_invalid", s.called_invalid},
                                         {"keepalives", s.keepalives},
                                         {"losses", losses_},
                                         {"recoveries", recoveries_},
                                         {"failed_starts", failed_starts_},
                                         {"no_memory", no_memory_}};
    emit("netvsc", std::span<const vtr::telemetry::counter>(v));
  }

private:
  [[nodiscard]] vtr::hyperv::netvsc_slots slots() const noexcept {
    return vtr::hyperv::netvsc_slots::most(config_.ring_pages * page_bytes,
                                           config_.receive_pages * page_bytes);
  }

  // What stop() gave back is used again; what the host or the bus kept is taken anew.
  bool fill_memory() noexcept {
    const auto fill = [this](vtr::lease& part, std::size_t bytes) noexcept {
      if (part.empty())
        part = source_.take((bytes + page_bytes - 1) / page_bytes);
      return !part.empty();
    };
    return fill(memory_.rings, 2 * config_.ring_pages * page_bytes) &&
           fill(memory_.receive_buffer, config_.receive_pages * page_bytes) &&
           fill(memory_.work, slots().work_bytes()) &&
           fill(memory_.records, slots().record_bytes());
  }

  vtr::task<bool> attempt(vtr::hyperv::channel_offer offer, vtr::io::cancel_token stop) {
    try {
      const bool up = co_await nic.start(
          offer, std::exchange(memory_, {}),
          {.vp = vp_, .out_ring_bytes = config_.ring_pages * page_bytes, .slots = slots()}, stop);
      if (up) {
        started_ = ex_->now();
        const auto mac = nic.mac().bytes;
        const auto version = static_cast<unsigned>(nic.version());
        print_("network: NetVSC %u.%u, %02x:%02x:%02x:%02x:%02x:%02x, link %s\n", version >> 16,
               version & 0xffff, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
               nic.link_up() ? "up" : "down");
      }
      co_return up;
    } catch (const vtr::failure& failed) {
      ++failed_starts_;
      print_("network: the adapter does not start: %s\n", failed.what());
    }
    co_return false;
  }

  // False if the host keeps the channel.
  vtr::task<bool> let_go() {
    try {
      memory_ = co_await nic.stop();
      co_return true;
    } catch (const vtr::failure& failed) {
      print_("network: the host does not let go of the adapter: %s\n", failed.what());
    }
    co_return false;
  }

  // Until the device ends or `stop`.
  vtr::task<void> receive(vtr::net::stack& stack, vtr::buffer_pool& rx_pool,
                          vtr::io::cancel_token stop) {
    vtr::io::linked_cancel_source session(stop);
    receiving_ = &session.source();
    co_await vtr::net::receive_loop(stack, nic, rx_pool, session.token());
    receiving_ = nullptr;
  }

  void say_loss() noexcept {
    ++losses_;
    try {
      nic.check();
    } catch (const vtr::failure& failed) {
      print_("network: the adapter ended: %s\n", failed.what());
    }
  }

public:
  vtr::hyperv::netvsc nic; // polled by the event loop

private:
  vtr::exec::executor* ex_;
  vtr::hyperv::vmbus* bus_;
  std::uint32_t vp_;
  [[no_unique_address]] Memory source_;
  print_fn print_;
  adapter_config config_;
  vtr::hyperv::netvsc_memory memory_;           // while the device is stopped
  vtr::io::cancel_source* receiving_ = nullptr; // the receive loop's, while it runs
  vtr::time::instant started_{};
  retry_pause pause_;
  std::uint64_t offers_dropped_ = 0; // of the bus's, those said
  std::uint64_t losses_ = 0, recoveries_ = 0, failed_starts_ = 0, no_memory_ = 0;
};

} // namespace vtr::web_host::hyperv_guest
