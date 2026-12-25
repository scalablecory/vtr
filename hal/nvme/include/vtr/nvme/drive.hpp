// An NVMe drive of a PC as one object (decision 0246): a block device that starts with one call,
// sleeps until the drive interrupts, and does not wait for a drive that is lost.
//
//   nvme::drive drive(pc, time);                      // pc: the machine's pci::host
//   co_await drive.start(pc.first(nvme::is_drive), {.interrupt = line});
//   co_await drive.read_blocks(0, 1, std::move(buffer));
//
// with `drive` among the sources of exec::run. The memory for the drive's queues comes from the
// page heap at the start, and goes back when the drive is switched off. `nvme::device` (nvme.hpp)
// does the work, and stays for a program that has its own memory, registers or polls.
//
// The start waits as long as the drive says that it needs (CAP.TO, up to 127 s), and sleeps a
// millisecond between two looks.
//
// Every request ends. After drive_options::time_limit the drive is switched off: its DMA ends at
// the PCI function, so that it writes to no buffer any more, and each request that is out ends
// with timed_out, also those that the drive would have answered. While requests are out the
// drive's status is read once a second: one that was pulled out, was reset or reports a fatal
// error ends them with io_failure. Later requests end with closed.
//
// The drive does not start again by itself, since only the program knows what it had written.
// find_medium() starts it again. If it was switched off with writes that no flush had confirmed,
// they may be lost, and the next flush() fails once with io_failure.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/time/time.hpp>

namespace vtr::nvme {

// Which of a machine's PCI functions are NVMe drives, for pci::host's all() and first().
inline constexpr auto is_drive = [](const auto& function) noexcept {
  return function.class_code() == pci_class && function.subclass() == pci_subclass &&
         function.read8(pci::reg::revision + 1) == pci_prog_if;
};

constexpr vtr::errc to_errc(init_error why) noexcept {
  switch (why) {
  case init_error::absent:
    return vtr::errc::not_connected;
  case init_error::disable_timeout:
  case init_error::ready_timeout:
  case init_error::admin_timeout:
    return vtr::errc::timed_out;
  case init_error::controller_fatal:
  case init_error::admin_failed:
    return vtr::errc::io_failure;
  case init_error::no_memory:
    return vtr::errc::no_space;
  default:
    return vtr::errc::unsupported;
  }
}
inline constexpr vtr::error_domain init_error_domain{
    "nvme start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

// What `drive` says besides the init_errors.
enum class drive_error : std::uint8_t {
  nobody,        // start() was given no place
  not_ready,     // the time that the drive asked for is over
  no_interrupts, // it can send none, and the start was given a line
  no_memory,     // the page heap has none for the queues
  busy,          // another start runs
  mute,          // a request was out for longer than the limit
  off,           // it was not started, or was switched off
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(drive_error why) noexcept {
  switch (why) {
  case drive_error::nobody:
    return "this machine has no NVMe drive";
  case drive_error::not_ready:
    return "the drive is there and does not get ready in the time that it asked for";
  case drive_error::no_interrupts:
    return "the drive cannot send interrupts: start it without one, and it is polled";
  case drive_error::no_memory:
    return "there is no memory for the drive's queues";
  case drive_error::busy:
    return "the drive is being started";
  case drive_error::mute:
    return "the drive stopped answering and was switched off: it can be started again";
  case drive_error::off:
    return "the drive is switched off";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(drive_error why) noexcept {
  switch (why) {
  case drive_error::nobody:
    return vtr::errc::not_connected;
  case drive_error::not_ready:
  case drive_error::mute:
    return vtr::errc::timed_out;
  case drive_error::no_interrupts:
    return vtr::errc::unsupported;
  case drive_error::no_memory:
    return vtr::errc::no_space;
  case drive_error::busy:
    return vtr::errc::no_buffer_space;
  case drive_error::off:
    return vtr::errc::closed;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain drive_error_domain{
    "nvme", [](std::uint16_t why) noexcept { return describe(static_cast<drive_error>(why)); }};
constexpr const vtr::error_domain& domain_of(drive_error) noexcept { return drive_error_domain; }

// How a drive is started.
struct drive_options {
  // The message that the drive sends when it has done something. Without it the drive is polled
  // while requests are out, and the processor does not sleep for longer than poll_period.
  std::optional<machine::msi_message> interrupt{};
  // One slow request costs all of them: at the limit the drive is switched off, and every request
  // that is out ends, also those that the drive would have answered. The limit is for a drive
  // that is lost, and not for a request that is late. It counts from the request's submission,
  // and is the limit of each of the start's own commands too. More than 0, a day at most.
  time::duration time_limit = time::seconds(30);
  std::uint32_t nsid = 0; // the namespace; 0: the first active one
  // The largest request, before the drive's own limit. 512 at least.
  std::uint32_t max_transfer_bytes = config{}.max_transfer_bytes;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return time_limit > time::duration{} && time_limit <= time::seconds(24 * 3600) &&
           max_transfer_bytes >= 512;
  }
};

// How long the processor may sleep while a drive without an interrupt has requests.
inline constexpr time::duration poll_period = time::microseconds(10);
// How often a drive that has requests is asked whether it is still well. An answer whose
// interrupt was lost is found then too.
inline constexpr time::duration status_period = time::seconds(1);

namespace detail {
template <io::timer_service T, std::size_t QueueDepth, class Drive>
struct request_watch;
template <class Opened>
class opened_registers;
} // namespace detail

// The block device (above). `Pc` is a pci::host, or what stands for one on the bench
// (testing/sim_pc.hpp); it and `time` outlive the drive. All of it runs on one core.
template <class Pc, io::timer_service T, std::size_t QueueDepth = 32>
class drive {
  using registers_type = detail::opened_registers<typename Pc::opened_type>;
  using watch_type = detail::request_watch<T, QueueDepth, drive>;

public:
  using device_type = device<registers_type, typename Pc::dma_type, QueueDepth, watch_type>;

  drive(Pc& pc, T& time) noexcept : pc_(&pc), timers_(&time) { dev_.watch_.timers = &time; }
  drive(const drive&) = delete;
  drive& operator=(const drive&) = delete;
  // Switches it off, as shutdown() does. No start() or find_medium() may be running.
  ~drive() { shutdown(); }

  // Starts the drive at `place`, whole or not at all: after a throw it holds no memory and does
  // no DMA. A drive that runs is shut down first. Nothing at all runs on the function before: a
  // driver that has it is stopped by the caller. Panics unless `options` are valid().
  // Throws: `io_failure` with not_connected (no place, nobody at it, or it was pulled out),
  // timed_out (it did not get ready or did not answer a command) or io_failure (it is broken);
  // `invalid_argument` (unsupported) for a drive that cannot be used, or not with interrupts;
  // `out_of_space` (no_space) without memory; `state_conflict` (closed) if shutdown() was called
  // meanwhile, and (no_buffer_space) while another start runs.
  task<void> start(std::optional<pci::address> place, drive_options options = {});

  // Starts the drive again at its place if it is switched off, or if it was reset or pulled out
  // since the last request. Does nothing to one that runs. The errors are start()'s codes;
  // no_buffer_space while a start runs, and canceled after `stop`. A drive that did not get
  // ready is not asked again (timed_out, at once) until start() is called.
  // Throws: `out_of_space` for a refused coroutine frame.
  task<io::result<void>> find_medium(io::cancel_token stop = {});

  // Writes the drive's cache back and switches it off; every request in flight ends with
  // closed. The core waits for the drive meanwhile, seconds at most. Ends a start that runs.
  void shutdown() noexcept;

  // --- an io::block_device: concepts.hpp, and nvme::device's failures and values ---
  // A request also throws `io_failure` with timed_out at the limit, or io_failure when the drive
  // is gone; `state_conflict` (closed) when it is off.
  [[nodiscard]] io::block_geometry geometry() const noexcept { return dev_.geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   io::cancel_token stop = {}) noexcept {
    return dev_.read_blocks(lba, count, std::move(buffer), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) noexcept {
    return dev_.write_blocks(lba, std::move(data), stop, how);
  }
  // Fails once with io_failure when writes that no flush had confirmed may be lost.
  auto flush(io::cancel_token stop = {}) noexcept { return dev_.flush(stop); }

  // --- an event source, for exec::run ---
  bool poll() noexcept;
  // When poll() has something to do though no interrupt came; instant::max() without requests.
  [[nodiscard]] time::instant next_deadline() noexcept;

  [[nodiscard]] bool running() const noexcept { return dev_.running(); }
  // Where the last start() was. Nothing before the first.
  [[nodiscard]] std::optional<pci::address> place() const noexcept { return place_; }
  // Its counts, and what the drive says of itself.
  [[nodiscard]] const device_type& facts() const noexcept { return dev_; }

private:
  using stage = typename device_type::stage;
  enum class ending : std::uint8_t { runs, canceled, switched_off };
  struct attempt;

  // The start itself, at place_ with options_. Throws as start() does.
  task<ending> bring_up(io::cancel_token stop);
  [[nodiscard]] time::duration limit_of(stage at) const noexcept;
  // After a start that failed or was given up: no DMA, no memory.
  void undo() noexcept;
  [[nodiscard]] bool well() noexcept;

  Pc* pc_;
  T* timers_;
  registers_type registers_{};
  drive_options options_{};
  std::optional<pci::address> place_{};
  pci::bar_addresses before_{}; // where its registers were at the last start
  pci::interrupt_kind interrupts_ = pci::interrupt_kind::none;
  bool starting_ = false;  // bring_up() runs
  bool abandoned_ = false; // and shutdown() was called meanwhile
  bool gave_up_ = false;   // find_medium() waited for it in vain
  device_type dev_{};      // the last, so that it goes first
};

template <class Pc, class T>
drive(Pc&, T&) -> drive<Pc, T>;

} // namespace vtr::nvme

#include <vtr/nvme/detail/drive_impl.hpp> // IWYU pragma: export
