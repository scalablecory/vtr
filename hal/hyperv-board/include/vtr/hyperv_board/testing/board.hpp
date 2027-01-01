// hv::testing::board: a virtual machine on a simulated Hyper-V host, whose switch is on the cable
// of a simulated office (vtr/net_config/testing/office.hpp). A program for hv::board is tested on
// it as it is, with everything that the host and the network may do:
//
//   net::testing::office office;
//   hv::testing::board board(office);
//   net::machine net(board, {.hostname = "clip"});
//   board.after(time::seconds(5), [&] { board.take_adapter(); });
//   board.after(time::seconds(9), [&] { board.add_adapter(); });
//   net::run(net, [](auto& on) { return serve(on); });   // takes no time: the clock is a number
//
// The parts are public, to be told to fail: `host` (vmbus_host.hpp), `power` (shutdown_model.hpp)
// and adapter() (netvsp_model.hpp).
//
// Not for images.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/shutdown_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>
#include <vtr/hyperv_board/detail/lanes_on_bus.hpp>
#include <vtr/hyperv_board/detail/time_on_bus.hpp>
#include <vtr/hyperv_board/lanes_adapter.hpp>
#include <vtr/hyperv_board/network_adapter.hpp>
#include <vtr/hyperv_board/testing/lanes_core.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::testing {

// How a board begins, for tests of its beginning.
struct board_options {
  std::uint8_t number = 200; // of the machine: its random numbers follow from it
  bool has_adapter = true;   // from the start
  vtr::hyperv::adapter_options adapter = {};
  std::function<void(vmbus_host&)> prepare = {}; // the host, before the machine meets it
};

// One computer in the office `at`, which outlives it, beside office::machine, which stays without
// an address then. `Card` and `Time` as for hv::basic_board.
template <class Card, class Time>
class basic_board {
public:
  using card_type = Card;
  using options = board_options;

  // Throws: as hv::board.
  explicit basic_board(vtr::net::testing::office& at, const options& how = {})
      : office_(&at), clock_(at.network.w.now()), number_(how.number), chance_(how.number),
        port_(at.network.seg, vtr::io::mac_address{{0x02, 0, 0, 0, 1, how.number}}),
        give_up_(at.network.w.now() + vtr::time::seconds(24 * 3600)), time_(vm_, how.adapter) {
    if (how.prepare)
      how.prepare(host);
    host.add(power.device);
    if (how.has_adapter)
      add_adapter();
    time_.join(events_);
    carrying_ = true;
    carried_.on_done = [](vtr::detached_hook* hook) noexcept {
      static_cast<carried*>(hook)->of->carrying_ = false;
    };
    carried_.of = this;
    if (!vtr::start_detached(carry_in(), &carried_, "a board's switch"))
      vtr::panic("hv::testing::board: no memory for the switch");
  }
  basic_board(const basic_board&) = delete;
  basic_board& operator=(const basic_board&) = delete;
  // Leaves the bus. Panics when the machine broke a rule of the host's.
  ~basic_board() {
    time_.leave(events_);
    no_more_.request_cancel();
    vtr::exec::event_loop(vm_.loop(), [this] { return !carrying_; }, events_);
    if (!host.violations.empty())
      vtr::panic(host.violations.front().c_str());
  }

  // --- what somebody does to the machine ---------------------------------------------------
  // `what` after `delay` of the office's time.
  void after(vtr::time::duration delay, std::function<void()> what) {
    office_->network.w.after(delay, std::move(what));
  }
  // Another adapter, with an address of its own or with the last one's. Only without one.
  void add_adapter(bool same_address = false) {
    VTR_ASSERT(!there_);
    const std::uint8_t last =
        same_address ? adapters_.back().mac[5] : static_cast<std::uint8_t>(1 + adapters_.size());
    adapters_.emplace_back(host);
    adapters_.back().mac = {0x00, 0x15, 0x5d, 0, number_, last};
    host.add(adapters_.back().device);
    there_ = true;
  }
  // The host takes the adapter away.
  void take_adapter() {
    VTR_ASSERT(there_);
    host.rescind(adapters_.back().device);
    there_ = false;
  }
  // The present adapter, or the last one.
  [[nodiscard]] netvsp& adapter() noexcept { return adapters_.back(); }

  // --- hv::board's ------------------------------------------------------------------------
  [[nodiscard]] guest& vm() noexcept { return vm_; }
  [[nodiscard]] const Card::kept_type& card() const noexcept { return time_.card; }
  // Requested by power.ask().
  [[nodiscard]] vtr::io::cancel_token off() { return time_.off(); }
  [[nodiscard]] bool wants_restart() noexcept { return vm_.granted_wish() == power_wish::restart; }

  // --- net::board -------------------------------------------------------------------------
  [[nodiscard]] vtr::exec::executor& loop() noexcept { return time_.program_loop(); }
  [[nodiscard]] vtr::random::seeded_source& entropy() noexcept { return chance_; }
  Card make_card(vtr::buffer_pool& frames) {
    time_.begin_network(events_);
    static constexpr typename Card::board_calls calls{
        .let_go =
            [](void* self, vtr::buffer_pool& its) noexcept {
              auto& on = *static_cast<basic_board*>(self);
              on.time_.let_go(on.events_, its);
            },
        .tell_news =
            [](void* self) noexcept {
              auto& on = *static_cast<basic_board*>(self);
              if (const std::string_view line = on.time_.news(); !line.empty())
                on.tell(line);
            }};
    return {time_.card, frames, this, calls};
  }
  bool poll() noexcept { return time_.poll(events_); }
  // A program that is still there after a day of the office's time ends the test with a panic.
  void wait(vtr::time::instant deadline) noexcept { time_.wait(events_, deadline); }
  // The lines of the board and of net::machine::tell, for the test.
  void tell(std::string_view line) noexcept { told_.emplace_back(line); }
  [[nodiscard]] const std::vector<std::string>& told() const noexcept { return told_; }

private:
  struct carried : vtr::detached_hook {
    basic_board* of = nullptr;
  };
  // The machine's events, the host's and the office's, which have one time.
  struct all_events {
    basic_board* of;
    bool poll() noexcept {
      auto& network = of->office_->network;
      of->clock_.follow(network.w.now());
      bool any = network.pass();
      any |= of->vm_.poll();
      any |= of->carry_out();
      return any;
    }
    void wait(vtr::time::instant deadline) noexcept {
      auto& network = of->office_->network;
      if (network.w.now() > of->give_up_)
        vtr::panic("hv::testing::board: the program has not ended after a day");
      // As guest::wait.
      if (!of->vm_.interrupts().before_sleep() || of->hypervisor_.woken())
        return;
      network.w.wait(std::min(
          {deadline, of->vm_.bus().next_deadline(), of->clock_.next_event(), network.deadline()}));
      of->clock_.follow(network.w.now());
    }
  };
  // What the adapter sent, to the cable.
  bool carry_out() noexcept {
    bool any = false;
    for (netvsp& each : adapters_)
      for (; !each.sent.empty(); each.sent.pop_front()) {
        any = true;
        if (each.media != 0) // the switch port's cable is out
          continue;
        auto frame = vtr::lease::borrow(each.sent.front());
        frame.commit(static_cast<std::uint32_t>(each.sent.front().size()));
        (void)port_.try_transmit(std::move(frame)); // it is copied; a full port loses it
      }
    return any;
  }
  // And back.
  vtr::task<void> carry_in() {
    std::vector<std::byte> space(2048);
    while (true) {
      const auto got = co_await port_.receive(vtr::lease::borrow(space), no_more_.token());
      if (!got.status)
        co_return;
      if (!there_ || adapters_.back().media != 0)
        continue;
      const auto bytes = got.buffer.bytes();
      adapters_.back().arrive(frame_bytes(bytes.begin(), bytes.end()));
    }
  }

  vtr::net::testing::office* office_;
  hypervisor hypervisor_;
  virtual_loop clock_;

public:
  vmbus_host host{hypervisor_, clock_};
  shutdown_service power{host}; // somebody chooses "Shut Down": power.ask()

private:
  std::deque<netvsp> adapters_; // each stays where it is
  bool there_ = false;          // the last of them is on the bus
  std::uint8_t number_;
  vtr::random::seeded_source chance_;
  vtr::sim::packet_port port_; // the switch, on the office's cable
  vtr::time::instant give_up_;
  std::vector<std::string> told_;
  machine vm_{host};
  vtr::io::cancel_source no_more_; // ends carry_in()
  carried carried_;
  bool carrying_ = false;

protected:
  all_events events_{this};
  Time time_;
};

// For hv::board.
class board : public basic_board<network_adapter, detail::time_on_bus<kept_adapter>> {
public:
  using basic_board::basic_board;
};

// For hv::lanes_board, with net::testing::with_cores around it. adapter() has what the host gives.
class lanes_board : public basic_board<lanes_adapter, detail::lanes_on_bus> {
public:
  using basic_board::basic_board;
  using core_part = lanes_core_part;

  [[nodiscard]] kept_lanes& lanes() noexcept { return time_.card; }
  void tell_shares() noexcept { tell(time_.shares()); }
  void start(lanes_adapter& /*card*/) {
    shares_out(1, 1, {}, [](void*, std::size_t) noexcept {}, nullptr);
  }
  void shares_out(std::size_t cores, std::size_t most, const spread_key& key,
                  void (*ring)(void* with, std::size_t core) noexcept, void* with) {
    time_.shares_out({.cores = cores, .most = most, .key = key, .ring = ring, .board = with});
  }
  void stay_out(std::size_t core) noexcept { time_.card.stay_out(core); }
  void take_lanes_back() noexcept { time_.card.take_lanes_back(); }
  [[nodiscard]] bool lanes_back() noexcept { return time_.lanes_back(events_); }
  [[nodiscard]] std::optional<std::size_t> lane_waited_for() const noexcept {
    return time_.card.waits_for();
  }
};

} // namespace vtr::hyperv::testing
