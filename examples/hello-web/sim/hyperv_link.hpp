// The Hyper-V side of hello-web's twin (hello_web_twin_hyperv, HELLO_TWIN_HYPERV): the
// application's host on the simulated segment has a NetVSC adapter in place of the simulated
// port. The adapter is on the simulated VMBus host (hal/hyperv's testing/ headers), owned,
// started, kept running and given up as the image has it (platforms/web-host/hyperv's
// hyperv_adapter.hpp and hyperv_boot.hpp, which found_nic.hpp uses), and bridged to the
// segment. The host's time is read at boot, as the image reads it (hyperv_time.hpp).
//
// What differs from the image: the world's clock drives the hypervisor's side and the guest's,
// in place of Hyper-V's clock and timer; the bus and the adapter are polled on every pass, not
// after an interrupt; the memory shared with the host is guest_memory's, which reports what is
// released while the host has it; the adapter's link reaches a counter, as the simulated web
// host has no carrier hook; a reset is counted; the time read from the host is kept, not given
// to web::ntp, whose start is the twin's own (environment::rtc).
#pragma once

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>
#include <vtr/web_host/hyperv_boot.hpp>
#include <vtr/web_host/hyperv_pages.hpp>
#include <vtr/web_host/hyperv_time.hpp>

namespace hello_twin {

namespace hv = vtr::hyperv;
namespace hv_model = vtr::hyperv::testing;
namespace hv_guest = vtr::web_host::hyperv_guest;

// What the adapter's owner printed since the last adapter was built.
inline std::string hyperv_console;
inline void print_hyperv(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
inline void print_hyperv(const char* fmt, ...) noexcept {
  std::array<char, 256> line{};
  va_list args;
  va_start(args, fmt);
  (void)std::vsnprintf(line.data(), line.size(), fmt, args);
  va_end(args);
  hyperv_console += line.data();
}

// The adapter's memory (hyperv_adapter.hpp's `Memory`).
struct guest_pages {
  hv_model::guest_memory* from;
  vtr::lease take(std::size_t pages) noexcept { return from->take(pages); }
};

// NetVSC under the stack of `Host` (a basic_sim_host), whose own port is the switch's side of
// the bridge from now on.
template <class Host>
class netvsc_link {
public:
  // Both outlive the object. The host's receive loop on its port ends; start() next.
  netvsc_link(vtr::exec::executor& executor, Host& host)
      : ex_(&executor), on_(&host), loop(executor.now()),
        bus(executor, hypervisor, synic_, {}, {}, hv_guest::record_pages()),
        network(executor, bus, interrupts_, 0, guest_pages{&memory_}, &print_hyperv) {
    hyperv_console.clear();
    synic_.enable_source(hv::vmbus_source, 0x40);
    interrupts_.asks_before_sleep();
    const auto mac = host.port.mac().bytes;
    std::copy(mac.begin(), mac.end(), port.mac.begin());
    hypervisor.add(port.device);
    hypervisor.add(clock.device);
    host.stop.request_cancel();
  }
  netvsc_link(const netvsc_link&) = delete;
  netvsc_link& operator=(const netvsc_link&) = delete;
  // After stop(), once stopped(). The host outlives this, so its stack goes back to its port.
  // Panics if the guest broke a rule of the hypervisor's: every case of the twin checks that.
  ~netvsc_link() {
    for (const std::string& rule : hypervisor.violations)
      std::fprintf(stderr, "the guest broke a rule of the host's: %s\n", rule.c_str());
    VTR_ASSERT(hypervisor.violations.empty() && hyper_.faults == 0);
    vtr::net::attach_device(on_->net, on_->port);
  }

  // The image's boot: `booted` once done. Then attach().
  void start() { launch(boot(), boot_end_); }
  // The stack on the adapter, and what keeps both running until stop().
  void attach() {
    vtr::net::attach_device(on_->net, network.nic);
    watch_.emplace(network, count_link{&link_changes, &on_->net});
    launch(bridge_in(), bridge_end_);
    launch(hv_guest::keep_or_reset(
               *ex_, network, on_->net, on_->rx, &print_hyperv, [out = &resets] { ++*out; },
               stop_.token()),
           keep_end_);
  }
  // Asks the host for its time once more: `host_time` once it has a value.
  void ask_time() {
    host_time.reset();
    launch(read_time(), time_end_);
  }
  void stop() noexcept { stop_.request_cancel(); }
  [[nodiscard]] bool stopped() const noexcept { return live_ == 0; }
  // Once stopped(): the machine leaves the bus, and the host lets go of what it kept: an adapter
  // that was lost while it sent had buffers of the stack's.
  void leave() { launch(leave_bus(), leave_end_); }

  // One pass of the image's run loop, and of the host's: true if anything happened.
  bool step() {
    loop.follow(ex_->now());
    hyper_.looks();
    bool progress = loop.poll();
    progress |= bus.poll();
    progress |= interrupts_.poll();
    progress |= network.nic.poll();
    progress |= network.poll();
    progress |= watch_ && watch_->poll();
    while (!port.sent.empty()) {
      vtr::lease frame = bridge_.try_acquire();
      if (frame.empty())
        break;
      const auto& sent = port.sent.front();
      std::memcpy(frame.append(static_cast<std::uint32_t>(sent.size())).data(), sent.data(),
                  sent.size());
      port.sent.pop_front();
      (void)on_->port.try_transmit(std::move(frame));
      ++frames_out;
      progress = true;
    }
    return progress;
  }
  // Before each sleep, as the image asks (asking_idle.hpp), and no interrupt ends it at once. If
  // not, another pass comes first.
  [[nodiscard]] bool may_sleep() noexcept { return interrupts_.before_sleep() && !hyper_.woken(); }
  [[nodiscard]] vtr::time::instant next_deadline() const noexcept {
    return std::min(bus.next_deadline(), loop.next_event());
  }

private:
  vtr::exec::executor* ex_;
  Host* on_;
  hv_model::hypervisor hyper_;

public:
  hv_model::virtual_loop loop;
  hv_model::vmbus_host hypervisor{hyper_, loop};
  hv_model::netvsp port{hypervisor}; // the switch port: what a test makes the host do
  hv_model::time_service clock{hypervisor, loop};

private:
  hv_model::guest_memory memory_{hypervisor};
  std::unique_ptr<std::array<hv::page, 2>> synic_pages_ =
      std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<hv_model::access> synic_{hv::features{~std::uint64_t{0}, true},
                                           (*synic_pages_)[0], (*synic_pages_)[1],
                                           hv_model::access{&hyper_}};
  hv::vmbus_interrupts interrupts_{synic_};

public:
  hv::vmbus bus;
  hv_guest::adapter<guest_pages> network;
  std::optional<hv_guest::boot> booted;
  std::optional<hv_guest::time_at_boot> host_time;
  unsigned link_changes = 0;
  unsigned resets = 0;
  std::uint64_t frames_in = 0, frames_out = 0; // over the bridge

private:
  // Another adapter's address goes to the stack, as in the image; the host's IPv4 address is
  // not a lease, so there is no DHCP client to tell.
  struct count_link {
    unsigned* changes;
    vtr::net::stack* stack;
    bool operator()(bool up, vtr::io::mac_address address) const noexcept {
      ++*changes;
      if (up && address != stack->mac()) {
        stack->set_mac(address);
        stack->announce_ipv6();
      }
      return true;
    }
  };
  // The end of one of the tasks started here.
  struct task_end : vtr::detached_hook {
    int* live = nullptr;
  };
  void launch(vtr::task<void> work, task_end& end) {
    ++live_;
    end.live = &live_;
    end.on_done = [](vtr::detached_hook* hook) noexcept { --*static_cast<task_end*>(hook)->live; };
    vtr::start_detached(std::move(work), &end);
  }

  vtr::task<void> boot() {
    const auto end =
        co_await hv_guest::bring_up(bus, {.vp = 0}, network, &print_hyperv, stop_.token());
    co_await read_time();
    booted = end;
  }
  vtr::task<void> leave_bus() {
    try {
      (void)co_await bus.disconnect();
      if (network.nic.lost()) // what it was sending comes back now
        (void)co_await network.nic.stop();
    } catch (const vtr::failure& e) {
      std::fprintf(stderr, "the bus was not left: %s\n", e.what());
    }
  }
  vtr::task<void> read_time() {
    host_time = co_await hv_guest::read_time(*ex_, bus, interrupts_, 0, guest_pages{&memory_},
                                             &print_hyperv, stop_.token());
  }
  // The segment's frames to the switch port. A port that fails is not among the twin's faults.
  vtr::task<void> bridge_in() {
    while (!stop_.token().requested()) {
      auto got = co_await on_->port.receive(bridge_.try_acquire(), stop_.token());
      if (!got.status) {
        co_await vtr::io::pause_until(*ex_, ex_->now() + vtr::time::milliseconds(10),
                                      stop_.token());
        continue;
      }
      const auto bytes = got.buffer.bytes();
      port.arrive(hv_model::frame_bytes(bytes.begin(), bytes.end()));
      ++frames_in;
    }
  }

  std::optional<hv_guest::link_watch<guest_pages, count_link>> watch_; // from attach()
  vtr::fixed_buffer_pool<2048, 64> bridge_;
  vtr::io::cancel_source stop_;
  int live_ = 0; // tasks started here that have not ended
  task_end boot_end_, bridge_end_, keep_end_, time_end_, leave_end_;
};

// `Base` (a basic_sim_network) whose host 2, the application's, is on NetVSC, started before
// add_host returns.
template <class Base>
class hyperv_network : public Base {
public:
  using host_type = typename Base::host_type;
  using Base::Base;
  ~hyperv_network() {
    if (!link)
      return;
    link->stop();
    (void)run_until([this] { return link->stopped(); }, vtr::time::seconds(60));
    link->leave();
    (void)run_until([this] { return link->stopped(); }, vtr::time::seconds(60));
  }

  template <class Configured = bool>
  host_type& add_host(std::uint8_t last_octet, Configured configured = true) {
    host_type& host = Base::add_host(last_octet, configured);
    if (last_octet != 2)
      return host;
    link.emplace(this->ex, host);
    link->start();
    VTR_ASSERT(run_until([this] { return link->booted.has_value(); }, vtr::time::seconds(60)) &&
               link->booted == hv_guest::boot::netvsc);
    link->attach();
    return host;
  }

  // The base's, with the adapter polled after the tasks have run, like every other source.
  bool pass() {
    const bool any = Base::pass();
    const bool stepped = link && link->step();
    return any || stepped || this->ex.has_ready();
  }
  template <class Done>
  bool run_until(Done&& done, vtr::time::duration limit = vtr::time::seconds(600)) {
    const vtr::time::instant end = this->w.now() + limit;
    while (!done()) {
      if (pass() || (link && !link->may_sleep()))
        continue;
      if (done())
        return true;
      if (this->ex.has_ready()) { // as in the base's
        pass();
        continue;
      }
      vtr::time::instant next = this->deadline();
      if (link)
        next = std::min(next, link->next_deadline());
      if (next == vtr::time::instant::max() && this->w.pending_events() == 0)
        return false; // stall
      if (std::min(next, this->w.next_event()) > end)
        return false;
      this->w.wait(next);
    }
    return true;
  }
  bool run(vtr::task<void> work, vtr::time::duration limit = vtr::time::seconds(600)) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    vtr::start_detached(std::move(work), &hook);
    return run_until([&] { return hook.done; }, limit);
  }

  std::optional<netvsc_link<host_type>> link; // before the base's hosts go
};

} // namespace hello_twin
