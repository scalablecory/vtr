// A virtual machine's network card as one object (decision 0265): an io::packet_device that starts
// with one call, sleeps until the card interrupts, and notices when the card is gone.
//
//   virtio::card card(pc, time, buffers);             // pc: the machine's pci::host
//   card.start(pc.first(virtio::is_card), {.interrupt = line});
//   auto got = co_await card.receive(std::move(buffer));
//
// with `card` among the sources of exec::run. The rings, eight pages, come from the page heap at
// the start and go back at shutdown(); up to 256 of the `buffers`, of 2048 bytes each, wait in the
// card meanwhile. `net_device` (net.hpp) does the work, and stays for a program that has its own
// registers, memory or vectors, or several queues.
//
// The object has 32 KB, too many for most stacks.
//
// The start is no coroutine. The core waits for the card, which answers within microseconds; for
// one that is broken it waits seconds.
//
// There is no limit on a receive: nobody says when a frame should come. While one waits, or
// while frames are being sent, the card is looked at once a second: a card that has given up or
// left the machine ends the receive with io_failure, and a frame whose interrupt was lost is found.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/virtio/detail/machine_function.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

namespace vtr::virtio {

// Which of a machine's PCI functions are virtio network cards, for pci::host's all() and first().
inline constexpr auto is_card = [](const auto& function) noexcept {
  return function.vendor() == pci_vendor && (function.device_id() == pci_device_net_modern ||
                                             function.device_id() == pci_device_net_transitional);
};

constexpr vtr::errc to_errc(init_error why) noexcept {
  switch (why) {
  case init_error::reset_timeout:
  case init_error::control_timeout:
    return vtr::errc::timed_out;
  case init_error::no_memory:
  case init_error::no_buffers:
    return vtr::errc::no_space;
  case init_error::config_unstable:
    return vtr::errc::io_failure;
  case init_error::no_version_1:
  case init_error::features_rejected:
  case init_error::queue_unavailable:
  case init_error::vector_rejected:
  case init_error::bad_queue:
    return vtr::errc::unsupported;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain init_error_domain{
    "virtio card start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

// What `card` says besides the init_errors.
enum class card_error : std::uint8_t {
  nobody,        // start() was given no place
  no_registers,  // no virtio card at this place, or its registers cannot be reached
  no_interrupts, // it can send none, and the start was given a line
  no_memory,     // the page heap has none for the rings
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(card_error why) noexcept {
  switch (why) {
  case card_error::nobody:
    return "this machine has no virtio network card";
  case card_error::no_registers:
    return "the device here is no virtio network card, or its registers cannot be reached";
  case card_error::no_interrupts:
    return "the card cannot send interrupts: start it without one, and it is polled";
  case card_error::no_memory:
    return "there is no memory for the card's rings";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(card_error why) noexcept {
  switch (why) {
  case card_error::nobody:
    return vtr::errc::not_connected;
  case card_error::no_registers:
  case card_error::no_interrupts:
    return vtr::errc::unsupported;
  case card_error::no_memory:
    return vtr::errc::no_space;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain card_error_domain{
    "virtio card",
    [](std::uint16_t why) noexcept { return describe(static_cast<card_error>(why)); }};
constexpr const vtr::error_domain& domain_of(card_error) noexcept { return card_error_domain; }

// How a card is started.
struct card_options {
  // The message that the card sends when a frame has come. Without it the card is polled while a
  // receive waits, and the processor does not sleep for longer than 100 us then.
  std::optional<machine::msi_message> interrupt{};
};

// The packet device (above). `Pc` is a pci::host, or what stands for one on the bench
// (testing/sim_pc.hpp); it, `time` and `buffers` outlive the card. All of it runs on one core.
template <class Pc, io::timer_service T>
class card {
  using function_type = detail::machine_function<Pc>;

public:
  using device_type = net_device<typename function_type::registers_type, typename Pc::dma_type>;

  card(Pc& pc, T& time, buffer_pool& buffers) noexcept
      : pc_(&pc), timers_(&time), buffers_(&buffers), function_(pc) {}
  card(const card&) = delete;
  card& operator=(const card&) = delete;
  ~card() { shutdown(); }

  // Starts the card at `place`, whole or not at all: after a throw it holds no memory and no
  // buffer, and does no DMA. A card that runs is shut down first, and what was in its rings is
  // gone; a receive that waits goes on with the new start. Nothing else runs on the function: a
  // driver that has it is stopped by the caller.
  // Throws: `io_failure` with not_connected (no place, nobody at it, or it left the machine),
  // timed_out (it does not react) or io_failure (its description cannot be read);
  // `invalid_argument` (unsupported) for a card that cannot be used, or not with interrupts;
  // `out_of_space` (no_space) without memory, or without buffers.
  void start(std::optional<pci::address> place, card_options options = {});

  // Ends its DMA, and gives the rings and all buffers back. A receive that waits ends with closed
  // at the next poll. Panics for a card that does not even stop: it may still write into them.
  void shutdown() noexcept;

  // --- an io::packet_device: concepts.hpp, and net_device's failures and values ---
  [[nodiscard]] auto receive(vtr::lease buffer, io::cancel_token stop = {}) noexcept {
    return device_.receive(std::move(buffer), stop);
  }
  // Throws: as net_device's; `io_failure` when the card is gone, `state_conflict` (closed) when it
  // does not run.
  io::outcome<void> try_transmit(vtr::lease frame) {
    return device_.try_transmit(std::move(frame));
  }
  io::outcome<void> try_transmit_segmented(vtr::lease frame, std::uint32_t segment_size) {
    return device_.try_transmit_segmented(std::move(frame), segment_size);
  }
  // io::bounded_packet_device.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept { return device_.has_room(frames); }
  [[nodiscard]] io::mac_address mac() const noexcept { return device_.mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return device_.capabilities();
  }
  // Whether the host vouches for the checksum of the frame that the last receive gave.
  [[nodiscard]] bool rx_checksum_ok() const noexcept { return device_.rx_checksum_ok(); }

  // Whether the cable is in, as of the start or the last link_changed().
  [[nodiscard]] bool link_up() const noexcept { return device_.link_up(); }
  // Looks at the cable, and gives its state if that changed since the last call. After it,
  // ready() says whether the card is still there. io::link_change (link_change.hpp) waits for a
  // change.
  std::optional<bool> link_changed() noexcept { return device_.link_changed(); }

  // --- an event source, for exec::run ---
  bool poll() noexcept;
  // When poll() has something to do though no interrupt came; instant::max() when nobody waits.
  [[nodiscard]] time::instant next_deadline() noexcept;

  // Whether it was started, and was there when it was last looked at.
  [[nodiscard]] bool ready() const noexcept { return device_.ready(); }
  // Where the last start() was. Nothing before the first.
  [[nodiscard]] std::optional<pci::address> place() const noexcept { return place_; }
  // The driver's counts, and what was agreed with the card.
  [[nodiscard]] const device_type& facts() const noexcept { return device_; }

private:
  static constexpr time::duration look_period = time::seconds(1);
  static constexpr time::duration poll_period = time::microseconds(100);

  Pc* pc_;
  T* timers_;
  buffer_pool* buffers_;
  std::optional<pci::address> place_{};
  time::instant look_at_{}; // the next look at whether it is there
  bool by_interrupt_ = false;
  function_type function_;
  device_type device_{}; // the last, so that it goes first
};

template <class Pc, class T>
card(Pc&, T&, buffer_pool&) -> card<Pc, T>;

} // namespace vtr::virtio

#include <vtr/virtio/detail/card_impl.hpp> // IWYU pragma: export
