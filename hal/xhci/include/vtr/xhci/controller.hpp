// The USB controller of a PC as one object (decision 0246): it starts with one call, and sleeps
// until the controller interrupts.
//
//   xhci::controller usb(pc, time);               // pc: the machine's pci::host
//   usb.start(pc.first(xhci::is_controller), {.interrupt = line});
//   usb::stick stick(usb, time);
//   usb::sockets sockets(usb, time, buffers, stick);
//
// with `usb` among the sources of exec::run. The class drivers and usb::sockets run over it as over
// a `host` (xhci.hpp), which does the work, and stays for a controller that is not on PCI or whose
// memory comes from elsewhere. Its memory comes from the page heap: 8 KB and what the controller
// asks for at the start, then 12 KB or so for each device, and goes back with the device or at
// shutdown().
//
// The start is no coroutine, and the core waits for the controller. One that works is ready within
// milliseconds; a broken one takes up to a second for each step: firmware's release of it, its
// halt, its reset and its start.
//
// A controller that stops, because it reports an error, answers no command, or was pulled out, ends
// every transfer with `closed`, and does no DMA after that; ready() is false, and start() may be
// called again. While a transfer runs the controller is looked at once a second, so that is known
// within a second, and an interrupt that was lost costs no more.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/controller.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/xhci/xhci.hpp>

namespace vtr::xhci {

// Which of a machine's PCI functions are such controllers, for pci::host's all() and first():
// serial bus (0c), USB (03), xHCI (30, in the programming interface's byte at 9).
inline constexpr auto is_controller = [](const auto& function) noexcept {
  return function.class_code() == 0x0c && function.subclass() == 0x03 && function.read8(9) == 0x30;
};

constexpr vtr::errc to_errc(init_error why) noexcept {
  switch (why) {
  case init_error::no_device:
    return vtr::errc::not_connected;
  case init_error::unsupported:
    return vtr::errc::unsupported;
  case init_error::reset_timeout:
  case init_error::halt_timeout:
    return vtr::errc::timed_out;
  case init_error::no_memory:
    return vtr::errc::no_space;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain init_error_domain{
    "xhci start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

// What `controller` says besides the init_errors.
enum class controller_error : std::uint8_t {
  nobody,        // start() was given no place
  no_interrupts, // it cannot send the interrupt that the start was given
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(controller_error why) noexcept {
  switch (why) {
  case controller_error::nobody:
    return "this machine has no USB controller of this kind";
  case controller_error::no_interrupts:
    return "the USB controller cannot send interrupts: start it without one, and it is polled";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(controller_error why) noexcept {
  return why == controller_error::nobody ? vtr::errc::not_connected : vtr::errc::unsupported;
}
inline constexpr vtr::error_domain controller_error_domain{
    "xhci",
    [](std::uint16_t why) noexcept { return describe(static_cast<controller_error>(why)); }};
constexpr const vtr::error_domain& domain_of(controller_error) noexcept {
  return controller_error_domain;
}

// How a controller is started.
struct controller_options {
  // The message that the controller sends when something has happened: by MSI-X, or by MSI where
  // it has no MSI-X. Without it the controller is polled while a transfer runs, and the processor
  // does not sleep for longer than poll_period.
  std::optional<machine::msi_message> interrupt{};
};

// How long the processor may sleep while a transfer runs without an interrupt: a microframe.
inline constexpr time::duration poll_period = time::microseconds(125);
// How often a controller is looked at while a transfer runs.
inline constexpr time::duration status_period = time::seconds(1);

// The controller (above), a usb::host_controller with numbered ports. `Pc` is a pci::host, or what
// stands for one on the bench (testing/sim_pc.hpp); it and `time` outlive the controller. All of
// it runs on one core.
template <class Pc, io::timer_service T>
class controller {
  using opened_type = typename Pc::opened_type;

public:
  using host_type = host<opened_type, typename Pc::dma_type>;
  using place_type = typename Pc::place_type;
  static constexpr bool translates_transactions = host_type::translates_transactions;

  controller(Pc& pc, T& time) noexcept : pc_(&pc), timers_(&time) {}
  controller(const controller&) = delete;
  controller& operator=(const controller&) = delete;
  ~controller() { shutdown(); }

  // Starts the controller at `place`, whole or not at all: after a throw it holds no memory, and
  // does no DMA. One that runs is shut down first. Its ports have power then; the devices in them
  // show within a tenth of a second.
  // Throws: `io_failure` with not_connected (no place, nobody at it, or it was pulled out) or
  // timed_out (it does not reset, halt or start); `invalid_argument` (unsupported) for one that
  // cannot send the interrupt, or without the registers or the page size of its kind;
  // `out_of_space` (no_space) without memory that it can reach.
  void start(std::optional<place_type> place, controller_options options = {});

  // Halts the controller and ends its DMA; every transfer ends with closed, and all memory goes
  // back. Of a controller that does not halt, in a tenth of a second, the DMA is ended at its PCI
  // function, with the same result.
  void shutdown() noexcept;

  // Whether it was started and has not stopped.
  [[nodiscard]] bool ready() const noexcept { return host_.ready(); }
  // Where the last start() was. Nothing before the first.
  [[nodiscard]] std::optional<place_type> place() const noexcept { return place_; }
  // The driver's counts, and what else it knows of the controller.
  [[nodiscard]] const host_type& facts() const noexcept { return host_; }

  // --- a usb::host_controller with ports 1 to ports(): as host's ---
  [[nodiscard]] unsigned ports() const noexcept { return host_.ports(); }
  [[nodiscard]] unsigned port_major(unsigned port) const noexcept {
    return host_.port_major(port);
  }
  usb::port_status port(unsigned number) noexcept { return host_.port(number); }
  void set_port_reset(unsigned port, bool on) noexcept { host_.set_port_reset(port, on); }
  port_view<controller> root_port(unsigned port) noexcept { return {*this, port}; }
  [[nodiscard]] bool has(std::uint8_t address) const noexcept { return host_.has(address); }
  void submit(usb::transfer& request) noexcept { host_.submit(request); }

  // --- an event source, for exec::run ---
  bool poll() noexcept;
  // When poll() has something to do though no interrupt came; instant::max() when nothing runs.
  [[nodiscard]] time::instant next_deadline() noexcept;

private:
  // Its DMA is over: what a controller that did not halt had kept goes back.
  void end_dma() noexcept;

  Pc* pc_;
  T* timers_;
  std::optional<place_type> place_{};
  opened_type function_{};
  bool on_ = false; // the function may master the bus
  bool by_interrupt_ = false;
  host_type host_{}; // the last, so that it goes first
};

} // namespace vtr::xhci

#include <vtr/xhci/detail/controller_impl.hpp> // IWYU pragma: export
