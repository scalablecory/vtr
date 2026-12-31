// A virtual machine on Hyper-V as net::machine takes it (net::board, decision 0269), so that a
// network program is the program for Linux:
//
//   hv::board board{&print_line};   // throws on another hypervisor, and says what is missing
//   net::machine net(board, {.hostname = "clip"});
//   net::run(net, [](auto& on) { return serve(on); });
//
// The machine is on the host's bus from the constructor to the destructor. Between the two its
// network adapter is started, and the next one when the host takes it away: the program sees a
// cable that was out, and a network that comes back. `vm()` has the rest of the machine: the
// host's time (read_host_time), its wish to switch off (shutdown_requested), and disks
// (disk_controller).
//
// A network that ends while the host does not answer has the machine leave the bus, and the next
// net::machine has it join again. In between `vm().running()` is false, and the host's devices and
// functions are not there.
//
// off() is requested when somebody shuts the machine down, for a program that then ends:
//
//   net::run(net, [&](auto& on) { return serve(on, board.off()); });
//
// A program that waits for the wish itself, with shutdown_requested, also ends that wait when it
// ends by itself, by exec::when_any or the token of exec::with_scope. `spawn`ed on `loop()`, the
// wait would keep net::run from returning; a detached one is still there when the board ends, which
// panics.
//
// Why there is no network is told as a line, once for each cause, with what cures it.
//
// A program on every processor of the machine takes a board of the platform's around this one:
//
//   static platform::multicore<hv::board> board(&print_line);
//   net::run_on_every_core(board, {.hostname = "clip"}, program);   // until off()
//
// That one is a lanes_board: each processor has a channel of the adapter for its own connections,
// if the host gives as many (decision 0292).
//
// For an image. On a desk and in tests: hv::testing::board (testing/board.hpp).
#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv/machine.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv_board/detail/lanes_on_bus.hpp>
#include <vtr/hyperv_board/detail/time_on_bus.hpp>
#include <vtr/hyperv_board/lanes_adapter.hpp>
#include <vtr/hyperv_board/lanes_core.hpp>
#include <vtr/hyperv_board/network_adapter.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// One for an image, since the processor's interrupts are its. Made before what is made from it, and
// destroyed after that; stays where it is. `Card` is the handle that its networks have, and
// `Time` the adapter's time on the bus (detail/).
template <class Card, class Time>
class basic_board {
public:
  using card_type = Card;
  // Where a line for the person at the machine goes, or null for nowhere.
  using print_line = void (*)(std::string_view line);

  // Waits for the host's answer: some milliseconds, and up to 10 s for a host that is silent.
  // Throws: what machine() throws, as `unsupported_feature` on another hypervisor, and
  // guest::run before its program.
  explicit basic_board(print_line print = nullptr, adapter_options options = {})
      : print_(print), time_(vm_, options) {
    time_.join(vm_);
  }
  basic_board(const basic_board&) = delete;
  basic_board& operator=(const basic_board&) = delete;
  // Stops the devices and leaves the bus, as guest::run does and within its bounds, and tells what
  // went wrong then. Panics when a coroutine still waits for the machine (above).
  ~basic_board() {
    time_.leave(vm_);
    if (const char* trouble = vm_.trouble())
      tell(trouble);
  }

  // The machine. Its run() panics, as it is on the bus already. Its loop is the drivers' alone.
  [[nodiscard]] guest& vm() noexcept { return vm_; }
  // Its clock, which all of its processors read.
  [[nodiscard]] const reference_clock& clock() const noexcept { return vm_.clock(); }
  // The network's card, for its counts and for why there is none.
  [[nodiscard]] const Card::kept_type& adapter() const noexcept { return time_.card; }

  // The switch of the device: requested by "Shut Down" in Hyper-V Manager, and by a wish to restart
  // (wants_restart). The host has our yes by then, so the program ends.
  // Throws: `out_of_space` without memory to listen for it, from the first call.
  [[nodiscard]] io::cancel_token off() { return time_.off(); }
  // Whether the host wants the machine to start again and not to stay off, once off() is requested.
  // Ask before the board ends, and reset the machine after that: the board says goodbye there.
  [[nodiscard]] bool wants_restart() noexcept { return vm_.granted_wish() == power_wish::restart; }

  // --- net::board ------------------------------------------------------------------------
  [[nodiscard]] exec::executor& loop() noexcept { return time_.program_loop(); }
  [[nodiscard]] x86_64::cpu_entropy& entropy() noexcept { return entropy_; }
  // Panics while the last card lives. Throws: as the constructor, when the host left something of
  // the last network's unanswered, and the machine has to join the bus again.
  Card make_card(buffer_pool& frames) {
    time_.begin_network(vm_);
    static constexpr typename Card::board_calls calls{
        .let_go =
            [](void* self, buffer_pool& its) noexcept {
              auto& on = *static_cast<basic_board*>(self);
              on.time_.let_go(on.vm_, its);
            },
        .tell_news =
            [](void* self) noexcept {
              auto& on = *static_cast<basic_board*>(self);
              if (const std::string_view line = on.time_.news(); !line.empty())
                on.tell(line);
            }};
    return {time_.card, frames, this, calls};
  }
  bool poll() noexcept { return time_.poll(vm_); }
  void wait(time::instant deadline) noexcept { time_.wait(vm_, deadline); }
  void tell(std::string_view line) noexcept {
    if (print_ != nullptr)
      print_(line);
  }

private:
  print_line print_;

protected:
  machine vm_;

private:
  x86_64::cpu_entropy entropy_;

protected:
  Time time_;
};

// With a channel for each processor of the machine: for a board of the platform's that has all of
// them (platform::multicore, which makes this of `board`). It prints which core has which channel
// when an adapter starts. A net::machine on it has one processor and one channel.
class lanes_board : public basic_board<lanes_adapter, detail::lanes_on_bus> {
public:
  using basic_board::basic_board;
  using other_core = lanes_core;

  // The adapter, for the other processors: their channels.
  [[nodiscard]] kept_lanes& adapter() noexcept { return time_.card; }
  using basic_board::adapter;
  // Prints how many frames each core's channel had since the board was made. Between two programs.
  void tell_shares() noexcept { tell(time_.shares()); }

  // --- net::board, and what net::run_on_every_core asks of one with such a card
  void start(lanes_adapter& /*card*/) {
    shares_out(1, 1, {}, [](void*, std::size_t) noexcept {}, nullptr);
  }
  // Throws: `out_of_space` without memory for the channels' records.
  void shares_out(std::size_t cores, std::size_t most, const spread_key& key,
                  void (*ring)(void* with, std::size_t core) noexcept, void* with) {
    time_.shares_out({.cores = cores, .most = most, .key = key, .ring = ring, .board = with});
  }
  void stay_out(std::size_t core) noexcept { time_.card.stay_out(core); }
  void take_lanes_back() noexcept { time_.card.take_lanes_back(); }
  [[nodiscard]] bool lanes_back() noexcept { return time_.lanes_back(vm_); }
  [[nodiscard]] std::optional<std::size_t> lane_waited_for() const noexcept {
    return time_.card.waits_for();
  }
};

// The board for one processor.
class board : public basic_board<network_adapter, detail::time_on_bus<kept_adapter>> {
public:
  using basic_board::basic_board;
  using on_every_core = lanes_board; // what platform::multicore<board> is made of
};

} // namespace vtr::hyperv
