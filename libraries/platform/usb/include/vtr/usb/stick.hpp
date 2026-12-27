// A block device that is whichever USB stick is plugged in: a taker for usb::sockets.
//
//   static usb::stick stick(controller, time);
//   usb::sockets usb(controller, time, buffers, stick);
//   ... beside usb.run(stop):
//   if (co_await stick.find_medium(stop))
//     co_await stick.read_blocks(0, 1, std::move(buffer), stop);
//
// It takes the first stick that comes, and when that one is gone, the next. A second object takes
// a second stick. The stick is asked nothing until find_medium(). Each stick is a new medium: its
// requests fail with not_connected until find_medium() succeeds. A request that runs when the
// stick is pulled out ends with not_connected too, within gone_limit. One that fails while the
// stick is plugged in says so at once, if the stick still answers a question.
//
// To say which stick is meant, give it a coroutine that may read the stick:
//
//   struct mine {
//     vtr::task<bool> operator()(auto& disk, usb::socket at);
//   };
//   static usb::stick stick(controller, time, mine{});
//
// find_medium() asks it once for each stick that came. One that is not wanted is given up until it
// is pulled out, and the next one that waits is asked. **Without it the first stick is taken**,
// which may be the one that the PC was started from.
//
// msc::disk (mass_storage.hpp) does the work: one request at a time, buffers that start at a
// multiple of 64 bytes, and a flush that fails once when writes may be lost, also after another
// stick was plugged in. The object has static storage with a controller that may keep a buffer
// for good (host.hpp). Each request is a task, with one of the disk's under it.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub_watch.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/socket.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb {

// How long a request that failed, on a stick that answers nothing more, waits to see whether the
// stick was pulled out: the hub that it
// is on may take two of its reads (interrupt_period) to say so, or of its looks
// (hub_poll_period), and then a few requests.
inline constexpr time::duration gone_limit = time::milliseconds(750);
static_assert(gone_limit >=
              interrupt_period(speed::high, 255) + interrupt_period(speed::high, 255));
static_assert(gone_limit >= hub_poll_period + hub_poll_period);

// The first stick will do.
struct any_stick {};

// Says whether a stick is the one that is meant (above). What it throws comes out of
// find_medium().
template <class W, class Disk>
concept stick_choice = std::same_as<W, any_stick> || requires(W& wanted, Disk& disk, socket at) {
  { wanted(disk, at) } -> std::same_as<task<bool>>;
};

// The block device, and the taker (above).
template <host_controller H, io::timer_service T, class Wanted = any_stick>
  requires stick_choice<Wanted, msc::disk<H, T>>
class stick {
public:
  using disk_type = msc::disk<H, T>;

  // `controller` and `timers` outlive it, and it outlives the usb::sockets that it is given to.
  stick(H& controller, T& timers, Wanted wanted = {})
      : timers_(&timers), disk_(controller, timers), wanted_(std::move(wanted)) {}
  stick(const stick&) = delete;
  stick& operator=(const stick&) = delete;
  ~stick() {
    if (users_ != 0) [[unlikely]]
      vtr::panic("usb: a stick was destroyed while a request ran (await the request first)");
  }

  // Makes the stick that is plugged in ready for requests, or looks again for the medium of the
  // one that is. not_connected at once with none plugged in, and for a card reader without a
  // card. no_buffer_space while a request or another find_medium() runs. Otherwise the errors of
  // msc::disk's start() and find_medium(), after which the stick stays the one to be asked.
  // Throws: what `wanted` threw, after which that stick is given up, and the next call asks the
  // next one; `out_of_space` for a refused coroutine frame. Not thrown is an io_failure of a
  // stick that was pulled out, or whose medium was: that is not_connected.
  task<io::result<void>> find_medium(io::cancel_token stop = {});

  // Lets go of the stick until it is pulled out, for another one. No request may be running
  // (it panics).
  void give_up() noexcept;

  // Whether a stick is there that was not given up, and where it is.
  [[nodiscard]] bool plugged() const noexcept { return now_ != state::none && !leaving_; }
  [[nodiscard]] socket at() const noexcept { return at_; }
  // 0 when no stick is plugged(), and with one a number that is another for each stick that was
  // plugged in; the stick is asked nothing. A card reader is a stick: that its card was changed is
  // not in it. For vtr::drive's changed().
  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept {
    return plugged() ? 2 * came_ + 1 : 0;
  }
  [[nodiscard]] T& timers() const noexcept { return *timers_; }
  // The counts, and what the stick and its medium are.
  [[nodiscard]] const disk_type& disk() const noexcept { return disk_; }
  // The choice that it was made with. Not to be changed while find_medium() runs.
  [[nodiscard]] Wanted& wanted() noexcept { return wanted_; }

  // --- an io::block_device: concepts.hpp, and msc::disk's failures ---
  using transfer = task_awaiter<io::completion<std::size_t>>;
  [[nodiscard]] io::block_geometry geometry() const noexcept { return disk_.geometry(); }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    return transfer(read(lba, count, std::move(buffer), stop));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    return transfer(write(lba, std::move(data), stop, how));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token stop = {}) {
    return task_awaiter<io::outcome<void>>(empty_cache(stop));
  }

  // --- for usb::sockets only ---
  bool connected(socket at, const device& found, std::span<const std::byte> configuration);
  task<void> disconnected(socket at);
  usb::wish wish() noexcept;

private:
  enum class state : std::uint8_t {
    none,    // no stick, or only given up ones
    plugged, // find_medium() has not taken it yet
    open,    // it is the one that is meant
  };
  // How far the wish for another stick is: made, asked for, and every offer made.
  enum class search : std::uint8_t { over, wished, asked };

  // Counts one that uses the disk.
  struct in_use {
    explicit in_use(stick& of) noexcept : stick_(&of) { ++stick_->users_; }
    in_use(const in_use&) = delete;
    in_use& operator=(const in_use&) = delete;
    ~in_use() { --stick_->users_; }
    stick* stick_;
  };

  // The bodies of the three requests.
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop);
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write how);
  task<io::outcome<void>> empty_cache(io::cancel_token stop);
  // Why no request can start, if none can.
  [[nodiscard]] std::optional<io::error> refusal(io::cancel_token stop) const noexcept;
  // The code of a request that failed with `why`: not_connected if the stick was pulled out.
  [[gnu::noinline]] task<io::error> explain(io::error why);
  // Whether the stick that is plugged in is the one that is meant; the errors of find_medium().
  [[gnu::noinline]] task<io::result<bool>> choose(io::cancel_token stop);
  // Waits until each stick that nobody has was offered, or one was taken.
  [[gnu::noinline]] task<void> wait_for_offers(io::cancel_token stop);

  T* timers_;
  disk_type disk_;
  device dev_{};
  msc::storage_function function_{};
  socket at_{};
  std::uint32_t came_ = 0; // sticks that connected() took
  std::uint8_t users_ = 0; // requests, and find_medium()'s use of the disk
  state now_ = state::none;
  search search_ = search::over;
  bool leaving_ = false; // it is gone, and disconnected() waits for the users
  bool finding_ = false; // find_medium() runs
  [[no_unique_address]] Wanted wanted_;
};

template <class H, class T>
stick(H&, T&) -> stick<H, T>;
template <class H, class T, class Wanted>
stick(H&, T&, Wanted) -> stick<H, T, Wanted>;

} // namespace vtr::usb

#include <vtr/usb/detail/stick_impl.hpp> // IWYU pragma: export
