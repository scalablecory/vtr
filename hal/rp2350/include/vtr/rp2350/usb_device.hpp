// The USB controller as a device (datasheet 12.7, release 9 of 19 November 2026): the driver that
// vtr/usb_device/device.hpp needs, for those who write a board's part. Full speed, one buffer for
// each direction of an endpoint, polled; its interrupt line only ends the processor's sleep.
//
//   (the block is fresh out of its reset, and clk_usb runs at 48 MHz)
//   rp2350::usb_controller usb(chip.at(base::usb), chip.at(base::usb_memory));
//   usb.start();
//   usb_device::device device(usb, text);
//
// **Two clocks.** The processor runs at 150 MHz and the controller at 48. It may read a buffer's
// control register while the program writes it, so the bit that hands a buffer over is written by
// itself, a cycle of the slower clock after the rest (12.7.3.7.1). A buffer that is out is taken
// back by the controller's own abort (EP_ABORT), never by a write.
//
// **A setup packet does not take back what lay ready for the request before it.** The host would
// take that for its new answer. So the driver takes it back when it sees the setup packet, and
// tells `doubtful` when it came too late: when the packet went while it was taken back, when data
// for the host had gone and the empty packet that ends such a request had not come, or when data
// had come where that empty packet belongs. What it cannot tell: the empty packet of a request
// without data that was gone at the first look. That is how each such request ends when the
// program is a little late, so it is no doubt. So a host that broke a request off, or missed its
// last ACK, and asks anew while the program is away, may get an answer of 0 bytes, or the whole one
// of the request before. A computer looks at the length and at the kind of what came.
//
// **How long a call may hold the program.** Each wait counts looks at a register, and a look takes
// 3 to 8 cycles, by what else uses the bus. The longest waits, at 150 MHz:
//
//                                               3 cycles   8 cycles
//   send() of SET_ADDRESS's end, no host left    0.8 ms     2.1 ms
//   the same calls when an abort never ends:
//     revoke(), stall(), unstall()               0.4 ms     1.1 ms
//     close(), connect(false), a setup packet    0.8 ms     2.1 ms
//     next_event() with a reset of the bus       1.6 ms     4.3 ms
//
// An abort that ends as it should takes less than a packet does, 50 us. SET_ADDRESS waits since the
// new address has to hold 2 ms after the empty packet (USB 2.0, 9.2.6.3).
//
// **A lost ACK.** The controller refuses (NAK) an OUT packet that the host repeats when no buffer
// is out. So a host that missed the ACK of a control transfer's last packet gives that request up
// after its own time, and the next one goes well. While a computer meets the device that may be any
// of its requests, and it may then begin the meeting again.
//
// What the data sheet does not say, and what this driver does about it, is a table in the
// component's tests/README.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/usb_device/controller.hpp>

namespace vtr::rp2350 {

namespace base {
// 2.2.5: the controller's registers, and its 4 kB of memory with the endpoints' control.
inline constexpr std::uintptr_t usb = 0x50110000, usb_memory = 0x50100000;
} // namespace base

namespace usb_regs { // 12.7.5
using regs::access;
struct addr_endp : regs::reg<0x000, std::uint32_t, access::rw> {};
struct main_ctrl : regs::reg<0x040, std::uint32_t, access::rw> {};
struct sof_rd : regs::reg<0x048, std::uint32_t, access::ro> {};
struct sie_ctrl : regs::reg<0x04c, std::uint32_t, access::rw> {};
struct sie_status : regs::reg<0x050, std::uint32_t, access::w1c> {};
struct buff_status : regs::reg<0x058, std::uint32_t, access::w1c> {};
struct ep_abort : regs::reg<0x060, std::uint32_t, access::rw> {};
struct ep_abort_done : regs::reg<0x064, std::uint32_t, access::w1c> {};
struct ep_stall_arm : regs::reg<0x068, std::uint32_t, access::rw> {};
struct usb_muxing : regs::reg<0x074, std::uint32_t, access::rw> {};
struct usb_pwr : regs::reg<0x078, std::uint32_t, access::rw> {};
struct intr : regs::reg<0x08c, std::uint32_t, access::ro> {};
struct inte : regs::reg<0x090, std::uint32_t, access::rw> {};

inline constexpr std::uint32_t main_enable = 1u << 0;
inline constexpr std::uint32_t sie_pull_up = 1u << 16, sie_tell_ep0 = 1u << 29;
inline constexpr std::uint32_t status_suspended = 1u << 4, status_resume = 1u << 11,
                               status_setup = 1u << 17, status_reset = 1u << 19;
inline constexpr std::uint32_t muxing_to_phy = 1u << 0, muxing_softcon = 1u << 3;
inline constexpr std::uint32_t pwr_vbus = 1u << 2, pwr_vbus_override = 1u << 3;
inline constexpr std::uint32_t irq_buffer = 1u << 4, irq_reset = 1u << 12, irq_suspend = 1u << 14,
                               irq_setup = 1u << 16, irq_frame = 1u << 17;
// The memory: the setup packet at 0, the endpoints' controls from 8 on, the buffers' from 0x80 on
// (tables 1303 to 1305).
inline constexpr std::uint32_t control_end = 0x100, ep0_buffer = 0x100, first_buffer = 0x180;
inline constexpr std::uint32_t ep_enable = 1u << 31, ep_tell = 1u << 29, ep_type_shift = 26;
inline constexpr std::uint32_t buffer_full = 1u << 15, buffer_data1 = 1u << 13,
                               buffer_stall = 1u << 11, buffer_available = 1u << 10,
                               buffer_length = 0x3ff;
// USBCTRL_IRQ of the processor's interrupt controller (3.2).
inline constexpr unsigned interrupt_line = 14;
} // namespace usb_regs

// The controller, as a usb_device::device_controller, whose header says what each function does.
// `Registers` and `Memory` are the buses of base::usb and base::usb_memory.
template <regs::bus Registers, regs::bus Memory = Registers>
class usb_controller {
public:
  static constexpr std::size_t packet = usb_device::packet_bytes;
  // Looks at a register: until an abort is done (a packet takes 50 us at most), and until the
  // status packet of SET_ADDRESS has gone.
  static constexpr unsigned abort_polls = 20'000, address_polls = 20'000;
  // Until the chip has written a buffer's control after its flag, a few cycles.
  static constexpr unsigned settle_polls = 64;
  // And for a setup packet that came during a call for the request before it.
  static constexpr unsigned overtaken_looks = 16;

  usb_controller(Registers registers, Memory memory) noexcept : r_(registers), m_(memory) {}
  usb_controller(const usb_controller&) = delete;
  usb_controller& operator=(const usb_controller&) = delete;

  // Sets a fresh controller up; no host sees it before connect().
  void start() noexcept;

  void connect(bool on) noexcept;
  void set_address(std::uint8_t to) noexcept {
    address_ = to;
    address_waits_ = true;
  }
  void open(std::uint8_t endpoint, usb::transfer_type type) noexcept;
  void close() noexcept;
  void send(std::uint8_t endpoint, std::span<const std::byte> bytes) noexcept;
  void receive(std::uint8_t endpoint) noexcept;
  void read(std::uint8_t endpoint, std::span<std::byte> out) noexcept;
  void stall(std::uint8_t endpoint) noexcept;
  void unstall(std::uint8_t endpoint) noexcept;
  bool revoke(std::uint8_t endpoint) noexcept;
  void watch_frames(bool on) noexcept;
  usb_device::event next_event() noexcept;

private:
  // An endpoint's direction by its place in the registers: 0 is EP0 IN, 1 EP0 OUT, 2 EP1 IN.
  static constexpr unsigned index_of(std::uint8_t endpoint) noexcept {
    return 2u * (endpoint & 0x0fu) + ((endpoint & 0x80) != 0 ? 0 : 1);
  }
  static constexpr std::uint8_t endpoint_of(unsigned index) noexcept {
    return static_cast<std::uint8_t>(index / 2 | (index % 2 == 0 ? 0x80 : 0));
  }
  static constexpr std::uint32_t bit(unsigned index) noexcept { return std::uint32_t{1} << index; }
  static constexpr std::uint32_t control_at(unsigned index) noexcept { return 0x80 + 4 * index; }
  static constexpr std::uint32_t buffer_at(unsigned index) noexcept {
    return index < 2 ? usb_regs::ep0_buffer
                     : usb_regs::first_buffer + static_cast<std::uint32_t>(packet) * (index - 2);
  }

  template <class R>
  std::uint32_t get() noexcept {
    return r_.template read<std::uint32_t>(R::offset);
  }
  template <class R>
  void put(std::uint32_t value) noexcept {
    r_.template write<std::uint32_t>(R::offset, value);
  }
  std::uint32_t control(unsigned index) noexcept {
    return m_.template read<std::uint32_t>(control_at(index));
  }
  void put_control(unsigned index, std::uint32_t value) noexcept {
    m_.template write<std::uint32_t>(control_at(index), value);
  }
  void tick() noexcept;
  void hand_over(unsigned index, std::uint32_t value) noexcept;
  bool take_back(unsigned index) noexcept;
  bool give_way(unsigned index) noexcept;
  void begin_anew() noexcept;
  void enable_interrupts() noexcept;
  bool setup_waits() noexcept {
    return (get<usb_regs::sie_status>() & usb_regs::status_setup) != 0;
  }
  usb_device::event take_setup() noexcept;
  bool in_doubt() noexcept;
  usb_device::event finished(unsigned index) noexcept;
  bool sleep_changed(bool sleeps) noexcept;

  Registers r_;
  Memory m_;
  // A bit for each direction of an endpoint, by index_of().
  std::uint32_t open_ = 0;    // it has an endpoint control; EP0 has none
  std::uint32_t out_ = 0;     // the controller has its buffer, or would without the halt
  std::uint32_t data1_ = 0;   // its next packet is DATA1
  std::uint32_t stalled_ = 0; // it is halted (not of EP0, whose stall ends by itself)
  std::uint8_t address_ = 0;
  bool address_waits_ = false; // for the end of the status packet
  bool giving_ = false;        // the request that runs has data for the host
  bool watching_ = false, asleep_ = false;
  bool sleep_line_stuck_ = false; // the interrupt of a changed suspend state is not used
};

template <class R, class M>
usb_controller(R, M) -> usb_controller<R, M>;

} // namespace vtr::rp2350

#include <vtr/rp2350/detail/usb_device_impl.hpp> // IWYU pragma: export
