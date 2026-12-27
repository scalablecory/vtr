// The network of a machine on Hyper-V (decision 0265): an io::packet_device that outlives its
// adapters.
//
//   hv::kept_adapter card(vm);
//   vm.run(serve(card), card);                                    // run() keeps it going
//   auto got = co_await card.receive(std::move(buffer), stop);    // in serve
//
// An adapter can be taken away in the machine's settings, and another be added; and one that
// failed has to be started again. All of that happens here, beside the program. What the program
// sees is a cable: while there is no adapter `link_up()` is false, a receive waits for the next
// one, and a frame that is sent is lost. `io::link_change` tells of it, and `why_gone()` says why.
// The next adapter may have another hardware address: ask for mac() when the cable is in again.
//
// `netvsc` (netvsc.hpp) does the work, and stays for a program that has its own memory or its own
// idea of what follows a failure.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// How much memory carries an adapter's frames.
struct adapter_options {
  std::size_t ring_pages = 64;     // of each of its two rings
  std::size_t receive_pages = 256; // the host makes a part of some 2 KB for each frame
  // The adapter panics on what this refuses: less than the driver works with, or more than the
  // host takes.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_pages >= 2 && ring_pages <= gpadl_pages_max / 2 && receive_pages >= 1 &&
           receive_pages <= netvsc_receive_buffer_max / shared_page_bytes;
  }
};

// The packet device (above). Not moved. It has 464 pages of the machine's while there is an
// adapter, fewer with smaller options, and one coroutine beside the program.
//
// A host that takes an adapter away, or falls silent, may never say that it is done with the
// memory. The host keeps it then, and the frames under way with it: their leases do not come
// back, so a pool that they are from has that many fewer. The next adapter gets other memory, for
// as long as the machine has some (withheld_pages).
class kept_adapter {
public:
  class receive_awaiter;

  // Make the machine first, so that it is destroyed last: a card gives it, as it ends, what the
  // host still has. A machine destroyed before its card panics. The card does nothing before the
  // machine's run().
  explicit kept_adapter(guest& vm, adapter_options options = {}) noexcept;
  // No receive waits, and run() has ended.
  ~kept_adapter();
  kept_adapter(const kept_adapter&) = delete;
  kept_adapter& operator=(const kept_adapter&) = delete;

  // --- an io::packet_device -------------------------------------------------------------
  // One at a time, while run() has the card: it panics on a card that run() was not given.
  // Values: canceled; message_too_long, the frame dropped.
  // Throws: `io_failure` (`guest_error::adapter_kept`), from the await, when the host keeps the
  // memory of an adapter that it still offers: there is no network any more in this run().
  [[nodiscard]] receive_awaiter receive(lease buffer, io::cancel_token token = {}) noexcept;
  // no_buffer_space, a value, when too much is on its way. Without an adapter the frame is lost,
  // and counted (frames_lost).
  // Throws: `invalid_argument` for an empty frame or one over the MTU, while there is an adapter;
  // `io_failure` as receive().
  io::outcome<void> try_transmit(lease frame);
  // The present adapter's or, without one, the last one's; zero before the first.
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return nic_.capabilities();
  }

  // --- the cable: what io::link_change asks ----------------------------------------------
  // Whether there is an adapter, and it is connected to a switch.
  [[nodiscard]] bool link_up() const noexcept { return nic_.running() && nic_.link_up(); }
  // link_up(), if it is another than at the last call; at the first call, if it is up. Panics as
  // receive() does.
  std::optional<bool> link_changed() noexcept {
    check_kept();
    if (link_up() == told_)
      return std::nullopt;
    told_ = !told_;
    return told_;
  }
  // False once receive() throws.
  [[nodiscard]] bool ready() const noexcept { return !lost_; }
  // Why there is no network, for the person who runs the program: what ended the last adapter.
  [[nodiscard]] const char* why_gone() const noexcept;

  // How many adapters were started.
  [[nodiscard]] std::uint64_t adapters() const noexcept { return adapters_; }
  // The frames that were sent while there was none, that were under way when one ended, or that
  // the host refused.
  [[nodiscard]] std::uint64_t frames_lost() const noexcept {
    return frames_lost_ + nic_.stats().send_failed;
  }
  // The pages that the adapters which ended in the last run() left with the host, all of one's
  // where receive() throws; zero when it has given everything back, as it has when the machine has
  // left the bus.
  [[nodiscard]] std::size_t withheld_pages() const noexcept;
  // The driver, for its version and its counts.
  [[nodiscard]] const netvsc& driver() const noexcept { return nic_; }

  // --- for guest::run --------------------------------------------------------------------
  bool poll() noexcept;
  // Starts the adapter that the host offers, and the next when it ends, until `stop`. The first
  // pause between two is a second, each one after it twice as long, and none over a minute.
  task<void> keep(io::cancel_token stop);
  // After keep(). Throws: as netvsc::stop.
  task<void> stop();
  // Whether it waited in vain for the host to answer about an adapter that is still there.
  [[nodiscard]] bool host_silent() const noexcept;

private:
  task<void> serve(channel_offer offer, io::cancel_token stop);
  task<void> finish_stop(task<netvsc_memory> stopping);
  void ended(const vtr::failure& why) noexcept;
  [[nodiscard]] std::size_t shared_pages() const noexcept;
  void count_gone(const netvsc_memory& back) noexcept;
  void check_kept() const noexcept;
  [[nodiscard]] netvsc_slots slots() const noexcept;
  bool deliver() noexcept;

  guest* vm_;
  adapter_options options_;
  netvsc nic_;
  detail::condition_list waits_; // keep()'s, for the adapter's end
  receive_awaiter* waiter_ = nullptr;
  const char* why_; // there is no adapter: a static text
  io::mac_address mac_{};
  bool told_ = false;   // what link_changed() said last
  bool silent_ = false; // the last adapter ended, or did not start, because the host was silent
  bool lost_ = false;   // the driver cannot be started again before the bus is left
  bool kept_ = false;   // keep() is at work
  std::uint64_t adapters_ = 0, frames_lost_ = 0;
  std::size_t pages_gone_ = 0; // that the adapters of this run() had, when they ended
};

// One receive. Not moved. Nothing is allocated.
class kept_adapter::receive_awaiter {
public:
  receive_awaiter(kept_adapter& card, lease buffer, io::cancel_token token) noexcept
      : card_(&card), result_{std::unexpected(io::error::canceled), std::move(buffer)},
        token_(token) {}
  receive_awaiter(const receive_awaiter&) = delete;
  receive_awaiter& operator=(const receive_awaiter&) = delete;
  ~receive_awaiter() {
    if (card_->waiter_ == this)
      card_->waiter_ = nullptr;
  }
  bool await_ready() noexcept;
  void await_suspend(std::coroutine_handle<> handle) noexcept;
  io::completion<std::size_t> await_resume();

private:
  friend class kept_adapter;
  struct cancel_type : io::cancel_registration {
    receive_awaiter* owner = nullptr;
  };
  bool finish() noexcept; // whether there is a result now

  kept_adapter* card_;
  io::completion<std::size_t> result_; // canceled, until it is something else
  io::cancel_token token_;
  cancel_type cancel_;
  std::coroutine_handle<> handle_;
  bool canceled_ = false;
};

inline kept_adapter::receive_awaiter kept_adapter::receive(lease buffer,
                                                           io::cancel_token token) noexcept {
  return {*this, std::move(buffer), token};
}
static_assert(io::packet_device<kept_adapter> && io::event_source<kept_adapter> &&
              io::link_device<kept_adapter>);

} // namespace vtr::hyperv
