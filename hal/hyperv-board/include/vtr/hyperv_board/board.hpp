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
// For an image. On a desk and in tests: hv::testing::board (testing/board.hpp).
#pragma once

#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/machine.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv_board/detail/time_on_bus.hpp>
#include <vtr/hyperv_board/network_adapter.hpp>
#include <vtr/hyperv_board/other_core.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// One for an image, since the processor's interrupts are its. Made before what is made from it, and
// destroyed after that; stays where it is.
class board {
public:
  using card_type = network_adapter;
  // For a board of it that has all of the machine's processors, as platform::multicore.
  using other_core = hyperv::other_core;
  // Where a line for the person at the machine goes, or null for nowhere.
  using print_line = void (*)(std::string_view line);

  // Waits for the host's answer: some milliseconds, and up to 10 s for a host that is silent.
  // Throws: what machine() throws, as `unsupported_feature` on another hypervisor, and
  // guest::run before its program.
  explicit board(print_line print = nullptr, adapter_options options = {})
      : print_(print), time_(vm_, options) {
    time_.join(vm_);
  }
  board(const board&) = delete;
  board& operator=(const board&) = delete;
  // Stops the devices and leaves the bus, as guest::run does and within its bounds, and tells what
  // went wrong then. Panics when a coroutine still waits for the machine (above).
  ~board() {
    time_.leave(vm_);
    if (const char* trouble = vm_.trouble())
      tell(trouble);
  }

  // The machine. Its run() panics, as it is on the bus already. Its loop is the drivers' alone.
  [[nodiscard]] guest& vm() noexcept { return vm_; }
  // Its clock, which all of its processors read.
  [[nodiscard]] const reference_clock& clock() const noexcept { return vm_.clock(); }
  // The network's card, for its counts and for why there is none.
  [[nodiscard]] const kept_adapter& adapter() const noexcept { return time_.card; }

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
  network_adapter make_card(buffer_pool& frames) {
    time_.begin_network(vm_);
    static constexpr network_adapter::board_calls calls{
        .let_go =
            [](void* self, buffer_pool& its) noexcept {
              auto& on = *static_cast<board*>(self);
              on.time_.let_go(on.vm_, its);
            },
        .tell_news =
            [](void* self) noexcept {
              auto& on = *static_cast<board*>(self);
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
  machine vm_;
  x86_64::cpu_entropy entropy_;
  detail::time_on_bus time_;
};

} // namespace vtr::hyperv
