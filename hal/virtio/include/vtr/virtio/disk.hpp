// A virtual machine's disk as one object (decision 0265): a block device that starts with one
// call, sleeps until the disk interrupts, and does not wait for a disk that is lost.
//
//   virtio::disk disk(pc, time);                          // pc: the machine's pci::host
//   disk.start(pc.first(virtio::is_disk), {.interrupt = line});
//   auto got = co_await io::must(disk.read_blocks(0, 1, std::move(buffer)));
//
// with `disk` among the sources of exec::run. The rings, two pages, come from the page heap at the
// start and go back at shutdown(). `timed_disk` (timed_disk.hpp) does the work, and stays for a
// program that has its own registers, memory or vectors.
//
// The start is no coroutine. The core waits for the disk, which answers within microseconds; for
// one that is broken it waits seconds.
//
// Every request ends. After disk_options::time_limit the disk is switched off, so that it writes
// to no buffer any more, and each request that is out ends with timed_out, also those that the
// disk would have answered. While requests are out the disk's status is read once a second: one
// that has given up or left the machine ends them with io_failure. One that gives up while nobody
// uses it says so by its interrupt, and is switched off too: running() is false then, and the next
// request ends with closed.
//
// The disk does not start again by itself, since only the program knows what it had written.
// find_medium() starts it again. If it was lost with writes that no flush had confirmed, the next
// flush() fails once with io_failure.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/time/time.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/detail/machine_function.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/timed_disk.hpp>

namespace vtr::virtio {

// Which of a machine's PCI functions are virtio disks, for pci::host's all() and first().
inline constexpr auto is_disk = [](const auto& function) noexcept {
  return function.vendor() == pci_vendor && (function.device_id() == pci_device_blk_modern ||
                                             function.device_id() == pci_device_blk_transitional);
};

constexpr vtr::errc to_errc(blk_init_error why) noexcept {
  switch (why) {
  case blk_init_error::reset_timeout:
    return vtr::errc::timed_out;
  case blk_init_error::no_memory:
    return vtr::errc::no_space;
  case blk_init_error::config_unstable:
    return vtr::errc::io_failure;
  case blk_init_error::no_version_1:
  case blk_init_error::features_rejected:
  case blk_init_error::queue_unavailable:
  case blk_init_error::vector_rejected:
  case blk_init_error::bad_geometry:
    return vtr::errc::unsupported;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain blk_init_error_domain{
    "virtio disk start",
    [](std::uint16_t why) noexcept { return describe(static_cast<blk_init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(blk_init_error) noexcept {
  return blk_init_error_domain;
}

// What `disk` says besides the blk_init_errors.
enum class disk_error : std::uint8_t {
  nobody,        // start() was given no place
  no_registers,  // no virtio disk at this place, or its registers cannot be reached
  no_interrupts, // it can send none, and the start was given a line
  no_memory,     // the page heap has none for the rings
  mute,          // a request was out for longer than the limit
  off,           // it was not started, or was switched off
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(disk_error why) noexcept {
  switch (why) {
  case disk_error::nobody:
    return "this machine has no virtio disk";
  case disk_error::no_registers:
    return "the device here is no virtio disk, or its registers cannot be reached";
  case disk_error::no_interrupts:
    return "the disk cannot send interrupts: start it without one, and it is polled";
  case disk_error::no_memory:
    return "there is no memory for the disk's rings";
  case disk_error::mute:
    return "the disk stopped answering and was switched off: it can be started again";
  case disk_error::off:
    return "the disk is switched off";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(disk_error why) noexcept {
  switch (why) {
  case disk_error::nobody:
    return vtr::errc::not_connected;
  case disk_error::no_registers:
  case disk_error::no_interrupts:
    return vtr::errc::unsupported;
  case disk_error::no_memory:
    return vtr::errc::no_space;
  case disk_error::mute:
    return vtr::errc::timed_out;
  case disk_error::off:
    return vtr::errc::closed;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain disk_error_domain{
    "virtio disk",
    [](std::uint16_t why) noexcept { return describe(static_cast<disk_error>(why)); }};
constexpr const vtr::error_domain& domain_of(disk_error) noexcept { return disk_error_domain; }

// How a disk is started.
struct disk_options {
  // The message that the disk sends when it has done something. Without it the disk is polled
  // while requests are out, and the processor does not sleep for longer than 10 us then.
  std::optional<machine::msi_message> interrupt{};
  // One slow request costs all of them: the limit is for a disk that is lost, and not for a
  // request that is late. More than 0, a day at most.
  time::duration time_limit = time::seconds(30);
  // The largest request, before the disk's own limit. 512 at least.
  std::uint32_t max_transfer_bytes = blk_config{}.max_transfer_bytes;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return time_limit > time::duration{} && time_limit <= time::seconds(24 * 3600) &&
           max_transfer_bytes >= 512;
  }
};

namespace detail {
template <std::size_t QueueDepth>
struct write_account;
} // namespace detail

// The block device (above). `Pc` is a pci::host, or what stands for one on the bench
// (testing/sim_pc.hpp); it and `time` outlive the disk. All of it runs on one core.
template <class Pc, io::timer_service T, std::size_t QueueDepth = 32>
class disk {
  using function_type = detail::machine_function<Pc>;
  using driver_type = timed_disk<typename function_type::registers_type, typename Pc::dma_type, T,
                                 QueueDepth, detail::write_account<QueueDepth>>;

public:
  using device_type = typename driver_type::device_type;

  disk(Pc& pc, T& time) noexcept : pc_(&pc), timers_(&time), function_(pc), driver_(time) {}
  disk(const disk&) = delete;
  disk& operator=(const disk&) = delete;
  ~disk() { shutdown(); }

  // Starts the disk at `place`, whole or not at all: after a throw it holds no memory and does no
  // DMA. A disk that runs is shut down first. Nothing else runs on the function: a driver that has
  // it is stopped by the caller. Panics unless `options` are valid().
  // Throws: `io_failure` with not_connected (no place, nobody at it, or it left the machine),
  // timed_out (it does not react) or io_failure (its description cannot be read);
  // `invalid_argument` (unsupported) for a disk that cannot be used, or not with interrupts;
  // `out_of_space` (no_space) without memory.
  void start(std::optional<pci::address> place, disk_options options = {});

  // Starts the disk again at its place if it is switched off or has given up. Does nothing to one
  // that runs. The errors are start()'s codes, and canceled after `stop`. A disk that did not
  // react is not asked again (timed_out, at once) until start() is called.
  // Throws: `out_of_space` for a refused coroutine frame.
  task<io::result<void>> find_medium(io::cancel_token stop = {});

  // Switches it off; every request in flight ends with closed. What was written is safe only after
  // a flush(). Panics for a disk that does not even stop: it may still write into the buffers.
  void shutdown() noexcept;

  // --- an io::block_device: concepts.hpp, and blk_device's failures and values ---
  // A request also throws `io_failure` with timed_out at the limit, or io_failure when the disk
  // has given up; `state_conflict` (closed) when it is off.
  [[nodiscard]] io::block_geometry geometry() const noexcept { return driver_.geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   io::cancel_token stop = {}) noexcept {
    return driver_.read_blocks(lba, count, std::move(buffer), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) noexcept {
    return driver_.write_blocks(lba, std::move(data), stop, how);
  }
  // Fails once with io_failure when writes that no flush had confirmed may be lost.
  auto flush(io::cancel_token stop = {}) noexcept { return driver_.flush(stop); }

  // --- an event source, for exec::run ---
  bool poll() noexcept;
  // When poll() has something to do though no interrupt came. Without requests that is once,
  // within a second of the program's last wake, and then instant::max().
  [[nodiscard]] time::instant next_deadline() noexcept;

  [[nodiscard]] bool running() const noexcept { return driver_.running(); }
  // Where the last start() was. Nothing before the first.
  [[nodiscard]] std::optional<pci::address> place() const noexcept { return place_; }
  // The driver's counts.
  [[nodiscard]] const device_type& facts() const noexcept { return driver_.facts(); }

private:
  // How often at most a disk without requests is asked for its status.
  static constexpr time::duration idle_look_period = time::seconds(1);
  static constexpr std::uint16_t queue_size = 128; // three places for each of 32 requests

  void bring_up();

  Pc* pc_;
  T* timers_;
  std::optional<pci::address> place_{};
  disk_options options_{};
  time::instant look_at_{}; // the next look at a disk that has no requests
  bool look_due_ = false;   // the program ran since the last one
  bool gave_up_ = false;    // the last start waited for it in vain
  function_type function_;
  driver_type driver_; // the last, so that it goes first
};

template <class Pc, class T>
disk(Pc&, T&) -> disk<Pc, T>;

} // namespace vtr::virtio

#include <vtr/virtio/detail/disk_impl.hpp> // IWYU pragma: export
