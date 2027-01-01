// The network of a machine on Hyper-V (decision 0265): an io::packet_device that outlives its
// adapters.
//
//   hv::kept_adapter card(vm);
//   vm.run(serve(card));                                   // which keeps it going
//   while (const auto frame = co_await card.receive(stop)) // in serve
//     look_at(*frame);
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
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/device.hpp>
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

class netvsc_further;        // netvsc_further.hpp
struct netvsc_spread_config; // netvsc_lanes.hpp
struct core_crew;            // kept_lanes.hpp

namespace detail {
// What an adapter keeps for the cores that have it together: nothing with one channel, and with
// several what kept_lanes.hpp says.
template <class Nic>
struct kept_crew {
  static constexpr bool several = false;
};
} // namespace detail

// Whether what a kept adapter does leads somewhere: there is one that works, or none that the host
// offers, or it is tried again. For who has the machine's time on the bus (hyperv-board).
enum class kept_standing : std::uint8_t {
  settled,
  under_way, // it is being started or stopped, for as long as the host takes to answer
  in_vain,   // the host owes an answer, and no adapter starts before the bus is left
};

// How much memory carries an adapter's frames.
struct adapter_options {
  // Of each of its two rings. A datagram goes in fragments only when all of them have a place: two
  // pages have 30, so with them one of more than about 44 kB is refused every time.
  std::size_t ring_pages = 64;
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
// memory. The host keeps it then, and the frames under way with it: a pool that they are from has
// that many fewer until the host answers after all or the machine has left the bus, and lives until
// then. The next adapter gets other memory, for as long as the machine has some (withheld_pages).
//
// `Nic` is the driver: kept_adapter has netvsc, and kept_lanes (kept_lanes.hpp) netvsc_lanes.
template <class Nic>
class basic_kept_adapter final : public device {
  static constexpr bool several = detail::kept_crew<Nic>::several; // channels

public:
  class receive_awaiter;
  class frame_awaiter;
  static constexpr bool mac_may_change = true; // what net::changing_card asks

  // Make the machine first, and the card before the machine's run(): it panics on a machine that
  // runs already, whose devices are at work by then. It does nothing before run().
  explicit basic_kept_adapter(guest& vm, adapter_options options = {}) noexcept;
  // No receive waits, and run() has ended.
  ~basic_kept_adapter();

  // --- an io::packet_device -------------------------------------------------------------
  // One at a time, and while a program runs: outside of run() it panics.
  // Values: canceled; message_too_long, the frame dropped.
  // Throws: `io_failure` (`guest_error::adapter_kept`), from the await, when the host keeps the
  // memory of an adapter that it still offers: there is no network any more in this run().
  [[nodiscard]] receive_awaiter receive(lease buffer, io::cancel_token token = {}) noexcept;
  // The next frame, for a program that has no buffers of its own: it lies in a page that the
  // card takes from its machine at the first call, and is valid until the next call. Empty when
  // stopped.
  // Throws: as above; `out_of_space` without memory for that page.
  [[nodiscard]] frame_awaiter receive(io::cancel_token stop);
  // no_buffer_space, a value, when too much is on its way. Without an adapter the frame is lost,
  // and counted (frames_lost).
  // Throws: `invalid_argument` for an empty frame or one over the MTU, while there is an adapter;
  // `io_failure` as receive().
  io::outcome<void> try_transmit(lease frame);
  // For who shares the adapter out (net::many_core_board): how many frames always find a place, for
  // which the ring counts them with the most page ranges, two each for a frame and its header; and
  // how many the host has not completed, as of the last poll.
  [[nodiscard]] std::size_t tx_places() const noexcept {
    return (options_.ring_pages - 1) * shared_page_bytes /
           packet_bytes(8 + 4 * 16, sizeof(nvsp_message));
  }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return nic_.sending(); }
  // io::bounded_packet_device, by these two.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept {
    return !nic_.running() || tx_in_flight() + frames <= tx_places();
  }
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
  using standing = kept_standing;
  [[nodiscard]] standing stands() const noexcept;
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
  [[nodiscard]] const Nic& driver() const noexcept { return nic_; }

  // --- with a channel for each core: kept_lanes.hpp says what these do ------------------------
  // Panics before the last crew has left. Throws: `out_of_space` without memory for the lanes.
  void shares_out(const core_crew& all)
    requires several;
  void take_lanes_back() noexcept
    requires several;
  // After it: whether the adapter has ended, or is lost with a host that does not answer; and
  // whether the host has no frame of another core's either. Where it keeps some, only a leave of
  // the bus gets them back. The first core's own are not looked at here.
  [[nodiscard]] bool adapter_ended() const noexcept
    requires several;
  [[nodiscard]] bool lanes_back() const noexcept
    requires several;
  void cores_left() noexcept
    requires several;
  // The core that the start or the end of an adapter waits for at the moment, if for one.
  [[nodiscard]] std::optional<std::size_t> waits_for() const noexcept
    requires several;
  // How many frames came and went on that core's lane, for the first core after cores_left().
  [[nodiscard]] std::uint64_t frames_of(std::size_t core) const noexcept
    requires several;
  // Likewise, how many datagrams to a group came on the lanes of all cores but the first.
  [[nodiscard]] std::uint64_t groups_on_lanes() const noexcept
    requires several;
  // For that core, which is not the first: its lane, whether it takes part, and with what.
  [[nodiscard]] netvsc_further& lane(std::size_t core) noexcept
    requires several;
  void join(std::size_t core, exec::executor& loop, vmbus_interrupts& interrupts,
            std::uint32_t vp) noexcept
    requires several;
  void stay_out(std::size_t core) noexcept
    requires several;

private:
  // --- a device --------------------------------------------------------------------------
  bool poll_device() noexcept override;
  // Starts the adapter that the host offers, and the next when it ends, until `stop`. The first
  // pause between two is a second, each one after it twice as long, and none over a minute.
  task<void> keep_going(io::cancel_token stop) override;
  // After keep_going(). Throws: as netvsc::stop.
  task<void> give_back() override;
  // Whether it waited in vain for the host to answer about an adapter that is still there.
  [[nodiscard]] bool waits_in_vain() const noexcept override;

  // One after another until `stop`. The stop of the last one is cut short by `leaves`, and then
  // left to give_back().
  task<void> keep_adapters(io::cancel_token stop, io::cancel_token leaves);
  task<void> keep_crews(io::cancel_token stop)
    requires several;
  [[nodiscard]] netvsc_spread_config spread() noexcept
    requires several;
  [[nodiscard]] std::size_t most_receive_pages() const noexcept
    requires several;
  task<void> serve(channel_offer offer, io::cancel_token stop);
  task<void> finish_stop(task<netvsc_memory> stopping);
  void ended(const vtr::failure& why) noexcept;
  [[nodiscard]] std::size_t receive_pages() const noexcept;
  [[nodiscard]] std::size_t work_pages() const noexcept;
  [[nodiscard]] std::size_t shared_pages() const noexcept;
  [[nodiscard]] lease receive_buffer();
  void count_gone(const netvsc_memory& back) noexcept;
  void check_kept() const noexcept;
  [[nodiscard]] netvsc_slots slots() const noexcept;
  bool deliver() noexcept;

  adapter_options options_;
  [[no_unique_address]] detail::kept_crew<Nic> crew_; // before nic_, which uses its lanes
  Nic nic_;
  detail::condition_list waits_; // keep_going()'s, for the adapter's end
  receive_awaiter* waiter_ = nullptr;
  lease page_; // receive(stop)'s, while it does not wait; empty before the first

  const char* why_; // there is no adapter: a static text
  io::mac_address mac_{};
  bool told_ = false;   // what link_changed() said last
  bool silent_ = false; // the last adapter ended, or did not start, because the host was silent
  bool lost_ = false;   // the driver cannot be started again before the bus is left
  bool kept_ = false;   // keep_going() is at work
  bool asking_ = false; // it starts or stops an adapter, or has one
  std::uint64_t adapters_ = 0, frames_lost_ = 0;
  std::size_t pages_gone_ = 0; // that the adapters of this run() had, when they ended
};

// The adapter with one channel.
using kept_adapter = basic_kept_adapter<netvsc>;

// One receive. Not moved. Nothing is allocated.
template <class Nic>
class basic_kept_adapter<Nic>::receive_awaiter {
public:
  receive_awaiter(basic_kept_adapter& card, lease buffer, io::cancel_token token) noexcept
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
  friend class basic_kept_adapter;
  friend class frame_awaiter;
  struct cancel_type : io::cancel_registration {
    receive_awaiter* owner = nullptr;
  };
  bool finish() noexcept; // whether there is a result now

  basic_kept_adapter* card_;
  io::completion<std::size_t> result_; // canceled, until it is something else
  io::cancel_token token_;
  cancel_type cancel_;
  std::coroutine_handle<> handle_;
  bool canceled_ = false;
  bool skips_long_ =
      false; // a frame over the buffer's size is dropped, and the next one waited for
};

// The same into the card's own page, which it has while it waits.
template <class Nic>
class basic_kept_adapter<Nic>::frame_awaiter {
public:
  frame_awaiter(basic_kept_adapter& card, lease page, io::cancel_token stop) noexcept
      : receive_(card, std::move(page), stop) {
    receive_.skips_long_ = true;
  }
  bool await_ready() noexcept { return receive_.await_ready(); }
  void await_suspend(std::coroutine_handle<> handle) noexcept { receive_.await_suspend(handle); }
  std::optional<std::span<const std::byte>> await_resume();

private:
  receive_awaiter receive_;
};

// `inline` for Clang, which else calls it and the constructor: 370 bytes of an image.
template <class Nic>
inline basic_kept_adapter<Nic>::receive_awaiter
basic_kept_adapter<Nic>::receive(lease buffer, io::cancel_token token) noexcept {
  return {*this, std::move(buffer), token};
}
extern template class basic_kept_adapter<netvsc>;
static_assert(io::bounded_packet_device<kept_adapter> && io::link_device<kept_adapter>);

} // namespace vtr::hyperv
