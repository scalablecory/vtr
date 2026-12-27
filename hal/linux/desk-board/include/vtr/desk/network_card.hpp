// A network card for a program that brings its own network stack, on a computer with Linux: the
// other end of its cable is a TAP device, a network device of Linux without hardware.
//
//   desk::network_card card(ring, "tap0"); // which is there and up, or this throws
//   while (const auto in = co_await io::link_change(card, loop, stop))
//     show(*in ? "the cable is in" : "the cable is out");
//
// `ip link set tap0 carrier off` pulls the cable out, and `carrier on` puts it back. A device that
// is taken down or deleted is a cable that is out, too: a receive waits, and a frame that is sent
// is lost. When there is a device of that name again, and it is up, the card goes on with it. So
// nothing ends the card but its destructor.
//
// It hears of the new device while a receive waits, and else finds it at the next look: that of
// link_changed(), as in io::link_change and net::machine, or of a send. It takes a look, too, to
// find that the device has got another name, or that what kept it from opening is over.
//
// The card never makes a device: one that a program makes goes with the program, and its network
// with it.
//
// For a desk and not for a server: each frame is copied once and costs some calls of Linux.
// Sources: the kernel's Documentation/networking/tuntap.rst, netdevice(7), rtnetlink(7).
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/desk/error.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::desk {

// What a program may set of its card.
struct card_options {
  // The card's hardware address. All zero: one that is made from the device's name, the same at
  // each start, so that a DHCP server gives the same address again. Two computers with a device
  // of one name on one network each need their own.
  io::mac_address mac{};
  // Is told, in a sentence, why there is no device and what cures it, and that it is back.
  // It may print, and calls nothing of the card. `teller` is its first argument.
  void (*tell)(void* teller, std::string_view line) noexcept = nullptr;
  void* teller = nullptr;
};

// The packet device (above). It belongs to the ring's thread, is not moved, and outlived by its
// ring, which must be turned (poll, wait) for a receive to end.
//
// Linux is never lent a caller's buffer: the card has one of its own, of 64 KiB, and copies each
// frame out of it. One coroutine works beside the program; its frame is from the default pool.
class network_card {
public:
  class receive_awaiter;

  // The device `name` must be there and up. Waits until Linux sends to it: a moment, and little
  // more than a second at most.
  // Throws: `invalid_argument` (desk::error::bad_name); `io_failure` with another desk::error for
  // the device's trouble, which is told too, and without one when Linux refuses something else;
  // `out_of_space` without memory.
  network_card(uring::ring& ring, std::string_view name, const card_options& options = {});
  network_card(const network_card&) = delete;
  network_card& operator=(const network_card&) = delete;
  // Waits for nothing and resumes nobody: what Linux still has is the card's own buffer, which
  // goes when Linux is done with it, or with the ring. A receive that still waits never ends, and
  // its coroutine is destroyed by who has it. The device is free for the next card when the ring
  // was turned once more.
  ~network_card();

  // --- io::packet_device -------------------------------------------------------------------
  // One at a time: a second one panics. Waits while there is no device.
  // Values: canceled; message_too_long for a frame that has no room in `buffer`, which is
  // dropped; no_buffer_space when the ring or the process has no room for the card's own read:
  // try again after a pause.
  [[nodiscard]] receive_awaiter receive(lease buffer, io::cancel_token stop = {}) noexcept;
  // The frame is Linux's, or lost, when this returns. One for a cable that is out is lost, and
  // counted. no_buffer_space, a value, when Linux has no memory for it.
  // Throws: `invalid_argument` for a frame without a whole Ethernet header, or over the MTU.
  io::outcome<void> try_transmit(lease frame);
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  // The MTU is that of the first device, but 576 at least and 1500 at most. It stays: Linux takes
  // frames of that length also from a later device with a smaller one.
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }

  // --- the cable, for io::link_change and net::machine ----------------------------------------
  // Whether there is a device that is up and has its cable in, and Linux sends to it, as of the
  // last look: that of link_changed or of a send.
  [[nodiscard]] bool link_up() const noexcept { return in_; }
  // Looks, and gives the state if it is another one than at the last call; at the first call, if
  // it is up. A device that is another than at the last call was out in between: that is told
  // first.
  std::optional<bool> link_changed() noexcept;
  // Always: a device that is gone may come back.
  [[nodiscard]] static constexpr bool ready() noexcept { return true; }
  // Why there is no device to use, as of the last look; empty while there is one, also with its
  // cable out.
  [[nodiscard]] std::optional<error> trouble() const noexcept { return trouble_; }

  // Counts since the card was made.
  struct stats_t {
    std::uint64_t received = 0; // frames that Linux sent
    std::uint64_t sent = 0;     // given to Linux
    std::uint64_t lost = 0;     // for a cable that was out, or refused by Linux
    std::uint64_t opened = 0;   // how often a device was opened, the first time included
  };
  [[nodiscard]] const stats_t& stats() const noexcept { return stats_; }

private:
  struct parked; // network_card.cpp: the coroutine's ways to wait for the program
  struct handing_over;
  // What Linux says of the device of that name now.
  struct looked {
    bool there = false, up = false;
    bool in = false; // up, with its cable, and Linux sends to it
    int index = 0;   // Linux's number of it: another device of the same name has another
  };

  task<void> work();
  [[nodiscard]] bool has_answer(bool in_vain) noexcept;
  [[nodiscard]] bool read_failed(io::error why) noexcept;
  void listen_for_news() noexcept;
  [[nodiscard]] looked look() const noexcept;
  void refresh() noexcept;
  bool open_device() noexcept;
  void close_device() noexcept;
  void set_trouble(std::optional<error> now, bool closed_tun = false) noexcept;

  uring::ring* ring_;
  std::array<char, 16> name_{}; // ends with a 0
  card_options options_;
  io::mac_address mac_{};
  std::uint16_t mtu_ = 1500;
  int ask_ = -1;  // a socket, for questions about the device
  int fd_ = -1;   // the device; -1 while there is none
  int news_ = -1; // while there is none: where Linux tells of its network devices
  int index_ = 0; // of the device that is open
  bool in_ = false, told_in_ = false;
  bool renewed_ = false;  // another device since link_changed() was last called
  bool replaced_ = false; // the device's name is another one's: close it when its read has ended
  bool held_ = false;     // room_ has a frame for the next receive
  std::optional<error> trouble_;
  lease room_; // the card's buffer; empty while Linux has it, and before the first read
  receive_awaiter* waiter_ = nullptr;
  io::cancel_source stop_;         // of what work() waits for in the ring
  std::coroutine_handle<> parked_; // work()'s, while it waits for a receive
  stats_t stats_;
  task<void> work_; // the last member: destroyed first, always suspended
};

// One receive. Not moved. Allocates nothing. The card outlives it, or it is destroyed without
// being resumed.
class network_card::receive_awaiter {
public:
  receive_awaiter(network_card& card, lease buffer, io::cancel_token stop) noexcept
      : card_(&card), result_{std::unexpected(io::error::canceled), std::move(buffer)},
        stop_(stop) {}
  receive_awaiter(const receive_awaiter&) = delete;
  receive_awaiter& operator=(const receive_awaiter&) = delete;
  ~receive_awaiter() {
    if (caller_ && card_ != nullptr)
      card_->waiter_ = nullptr;
  }
  [[nodiscard]] bool await_ready() const noexcept { return stop_.requested(); }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept;
  io::completion<std::size_t> await_resume() noexcept { return std::move(result_); }

private:
  friend class network_card;
  struct on_stop : io::cancel_registration {
    receive_awaiter* of = nullptr;
  };

  network_card* card_;                 // null once the card is gone
  io::completion<std::size_t> result_; // canceled, until it is something else
  io::cancel_token stop_;
  on_stop stopped_;
  std::coroutine_handle<> caller_; // while it waits
  bool canceled_ = false;          // while it waited
};

inline network_card::receive_awaiter network_card::receive(lease buffer,
                                                           io::cancel_token stop) noexcept {
  return {*this, std::move(buffer), stop};
}
static_assert(io::packet_device<network_card> && io::link_device<network_card>);

} // namespace vtr::desk
