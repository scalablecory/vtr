// An Intel network card of a PC as one object (decision 0246): an io::packet_device that starts
// with one call, sleeps until the card interrupts, and notices when the card is gone.
//
//   e1000::igb_card card(pc, time, buffers);          // pc: the machine's pci::host
//   card.start(pc.first(e1000::is_card<e1000::igb_chip>), {.interrupt = line});
//   auto got = co_await card.receive(std::move(buffer));
//
// with `card` among the sources of exec::run. `e1000e_card` is the 82574L's. The rings, 8 KB, come
// from the page heap at the start and go back at shutdown(); 255 of the `buffers`, of 2048 bytes
// each, wait in the card meanwhile. `nic_device` (nic.hpp) does the work, and stays for a program
// that has its own registers, memory or vectors.
//
// The start is no coroutine. The core waits for the card, which is ready within microseconds; for
// one that is broken it waits 1.5 seconds at most.
//
// There is no limit on a receive: nobody says when a frame should come. While one waits, or while
// frames are being sent, the card is looked at once a second: a card that was pulled out, or that
// lost its settings in a reset, ends the receive with io_failure, and a frame whose interrupt was
// lost is found.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/e1000/e1000e.hpp>
#include <vtr/e1000/igb.hpp>
#include <vtr/e1000/nic.hpp>
#include <vtr/e1000/pci.hpp>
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

namespace vtr::e1000 {

// Which of a machine's PCI functions are cards with this chip, for pci::host's all() and first().
template <class Chip>
inline constexpr auto is_card = [](const auto& function) noexcept {
  return function.vendor() == pci_vendor_intel && function.device_id() == Chip::pci_device;
};

constexpr vtr::errc to_errc(init_error why) noexcept {
  switch (why) {
  case init_error::bad_config:
    return vtr::errc::invalid_argument;
  case init_error::no_memory:
  case init_error::no_buffers:
    return vtr::errc::no_space;
  case init_error::no_mac:
    return vtr::errc::io_failure;
  case init_error::reset_timeout:
  case init_error::phy_timeout:
  case init_error::queue_timeout:
    return vtr::errc::timed_out;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain init_error_domain{
    "e1000 start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

// What `card` says besides the init_errors.
enum class card_error : std::uint8_t {
  nobody,        // start() was given no place
  no_interrupts, // it cannot send the interrupt that the start was given
  no_memory,     // the page heap has none for the rings
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(card_error why) noexcept {
  switch (why) {
  case card_error::nobody:
    return "this machine has no network card of this kind";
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
  case card_error::no_interrupts:
    return vtr::errc::unsupported;
  case card_error::no_memory:
    return vtr::errc::no_space;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain card_error_domain{
    "e1000", [](std::uint16_t why) noexcept { return describe(static_cast<card_error>(why)); }};
constexpr const vtr::error_domain& domain_of(card_error) noexcept { return card_error_domain; }

// How a card is started.
struct card_options {
  // The message that the card sends when a frame has come. Without it the card is polled while a
  // receive waits, and the processor does not sleep for longer than poll_period.
  std::optional<machine::msi_message> interrupt{};
};

// How long the processor may sleep while a receive waits on a card without an interrupt: 255
// buffers hold the smallest frames of 170 us at full speed.
inline constexpr time::duration poll_period = time::microseconds(100);
// How often a card is asked whether it is still there, while a receive waits or a frame is out.
inline constexpr time::duration status_period = time::seconds(1);

namespace detail {
template <class Opened, io::timer_service T, class Card>
struct clocked_waits;
} // namespace detail

// The packet device (above). `Pc` is a pci::host, or what stands for one on the bench
// (testing/sim_pc.hpp); it, `time` and `buffers` outlive the card. All of it runs on one core.
template <class Chip, class Pc, io::timer_service T>
class card {
  using opened_type = typename Pc::opened_type;
  using waits_type = detail::clocked_waits<opened_type, T, card>;

public:
  using device_type = nic_device<opened_type, typename Pc::dma_type, Chip, waits_type>;

  card(Pc& pc, T& time, buffer_pool& buffers) noexcept
      : pc_(&pc), timers_(&time), buffers_(&buffers) {
    dev_.around_.timers = &time;
  }
  card(const card&) = delete;
  card& operator=(const card&) = delete;
  ~card() { shutdown(); }

  // Starts the card at `place`, whole or not at all: after a throw it holds no memory and no
  // buffer, and does no DMA. A card that runs is shut down first, and what was in its rings is
  // gone; a receive that waits goes on with the new start. Nothing else runs on the function: a
  // driver that has it is stopped by the caller. The cable may need seconds after that
  // (link_up()).
  // Throws: `io_failure` with not_connected (no place, nobody at it, or it was pulled out),
  // timed_out (it does not react) or io_failure (it has no address of its own);
  // `invalid_argument` (unsupported) for a card without the registers of its kind, or that cannot
  // send the interrupt; `out_of_space` (no_space) without memory, or without 255 buffers.
  void start(std::optional<pci::address> place, card_options options = {});

  // Ends its DMA, and gives the rings and all buffers back. A receive that waits ends with closed
  // at the next poll. For a card that does not react the core waits a second.
  void shutdown() noexcept;

  // --- an io::packet_device: concepts.hpp, and nic_device's failures and values ---
  [[nodiscard]] auto receive(vtr::lease buffer, io::cancel_token stop = {}) noexcept {
    return dev_.receive(std::move(buffer), stop);
  }
  // A ring that is full is a reason to look whether the card is still there.
  // Throws: as nic_device's; `io_failure` when the card is gone, `state_conflict` (closed) when it
  // does not run.
  io::outcome<void> try_transmit(vtr::lease frame);
  // For who shares the card out (net::many_core_board): how many frames it has places for, 0 while
  // it does not run, and how many of them are taken as of now.
  [[nodiscard]] std::size_t tx_places() const noexcept {
    return dev_.ready() ? dev_.tx_ring_size() - 1u : 0;
  }
  [[nodiscard]] std::size_t tx_in_flight() noexcept { return dev_.look_in_flight(); }
  // io::bounded_packet_device.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept { return dev_.has_room(frames); }
  [[nodiscard]] io::mac_address mac() const noexcept { return dev_.mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return dev_.capabilities();
  }

  // Whether the cable is in, as of the start or the last link_changed().
  [[nodiscard]] bool link_up() const noexcept { return dev_.link_up(); }
  // Looks at the cable, and gives its state if that changed since the last call. After it,
  // ready() says whether the card is still there. io::link_change (link_change.hpp) waits for a
  // change.
  std::optional<bool> link_changed() noexcept { return dev_.link_changed(); }

  // --- an event source, for exec::run ---
  bool poll() noexcept;
  // When poll() has something to do though no interrupt came; instant::max() when nobody waits.
  [[nodiscard]] time::instant next_deadline() noexcept;

  // Whether it was started, and was there when it was last looked at.
  [[nodiscard]] bool ready() const noexcept { return dev_.ready(); }
  // Where the last start() was. Nothing before the first.
  [[nodiscard]] std::optional<pci::address> place() const noexcept { return place_; }
  // The driver's counts, and what waits in its rings.
  [[nodiscard]] const device_type& facts() const noexcept { return dev_; }

private:
  static constexpr std::size_t ring_bytes = device_type::memory_needed(max_ring, max_ring);

  // Whether the card is still there, and as start() set it up. One that is not is stopped as
  // failed: its receives and sends throw io_failure.
  bool look() noexcept;

  Pc* pc_;
  T* timers_;
  buffer_pool* buffers_;
  std::optional<pci::address> place_{};
  pci::bar_addresses before_{};  // where its registers were at the last start
  std::span<std::byte> rings_{}; // from the page heap, while it runs
  time::instant look_at_{};      // the next look at whether it is there
  bool by_interrupt_ = false;
  device_type dev_{}; // the last, so that it goes first
};

// The two chips' cards, whose other arguments the compiler finds: `igb_card card(pc, time, pool)`.
template <class Pc, io::timer_service T>
using e1000e_card = card<e1000e_chip, Pc, T>;
template <class Pc, io::timer_service T>
using igb_card = card<igb_chip, Pc, T>;

} // namespace vtr::e1000

#include <vtr/e1000/detail/card_impl.hpp> // IWYU pragma: export
