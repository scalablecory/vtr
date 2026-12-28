// The bodies of usb_device.hpp.
#pragma once

#include <algorithm>
#include <vtr/rp2350/usb_device.hpp>

namespace vtr::rp2350 {

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::start() noexcept {
  using namespace usb_regs;
  // The memory holds noise, or what another program left.
  for (std::uint32_t at = 0; at < control_end; at += 4)
    m_.template write<std::uint32_t>(at, 0);
  put<usb_muxing>(muxing_to_phy | muxing_softcon);
  // No pin tells of the cable's 5 V. The value first, then its override (table 1323).
  put<usb_pwr>(pwr_vbus);
  put<usb_pwr>(pwr_vbus | pwr_vbus_override);
  put<sie_ctrl>(sie_tell_ep0); // without the pull-down of a host, which a reset sets
  enable_interrupts();
  put<main_ctrl>(main_enable); // and the pins are no longer isolated
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::connect(bool on) noexcept {
  using namespace usb_regs;
  put<sie_ctrl>(sie_tell_ep0 | (on ? sie_pull_up : 0));
  if (on)
    return;
  begin_anew();
  put<sie_status>(status_setup | status_reset); // of the host that is gone
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::enable_interrupts() noexcept {
  using namespace usb_regs;
  put<inte>(irq_buffer | irq_reset | irq_setup | (sleep_line_stuck_ ? 0 : irq_suspend) |
            (watching_ || asleep_ ? irq_frame : 0));
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::watch_frames(bool on) noexcept {
  watching_ = on;
  enable_interrupts();
}

// At least one cycle of the controller: four of the processor's, and a read takes two or more.
template <regs::bus R, regs::bus M>
void usb_controller<R, M>::tick() noexcept {
  (void)get<usb_regs::sie_ctrl>();
  (void)get<usb_regs::sie_ctrl>();
}

// Gives the controller a buffer whose data are there. One that is halted keeps it for later. The
// toggle moves here, not at the packet's end: a halt may come between the two and set it to DATA0.
template <regs::bus R, regs::bus M>
void usb_controller<R, M>::hand_over(unsigned index, std::uint32_t value) noexcept {
  using namespace usb_regs;
  value |= (data1_ & bit(index)) != 0 ? buffer_data1 : 0;
  data1_ ^= bit(index);
  put_control(index, value);
  tick();
  put_control(index, value | ((stalled_ & bit(index)) != 0 ? buffer_stall : buffer_available));
  out_ |= bit(index);
}

// True when the controller had not used the buffer. It has none afterwards.
template <regs::bus R, regs::bus M>
bool usb_controller<R, M>::take_back(unsigned index) noexcept {
  using namespace usb_regs;
  if ((stalled_ & bit(index)) == 0) {
    put<ep_abort_done>(bit(index)); // of an earlier one whose end nobody waited for
    set_bits<ep_abort>(r_, bit(index));
    for (unsigned n = 0; n < abort_polls && (get<ep_abort_done>() & bit(index)) == 0; ++n) {
    }
  }
  const std::uint32_t was = control(index);
  const bool unused = (was & (buffer_available | buffer_stall)) != 0;
  put_control(index, was & (buffer_full | buffer_length));
  clear_bits<ep_abort>(r_, bit(index));
  if (unused) // the next packet has its toggle
    data1_ ^= bit(index);
  return unused;
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::open(std::uint8_t endpoint, usb::transfer_type type) noexcept {
  using namespace usb_regs;
  const unsigned index = index_of(endpoint);
  put_control(index, 0);
  data1_ &= ~bit(index);
  open_ |= bit(index);
  m_.template write<std::uint32_t>(
      0x8 + 4 * (index - 2),
      ep_enable | ep_tell | static_cast<std::uint32_t>(type) << ep_type_shift | buffer_at(index));
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::close() noexcept {
  using namespace usb_regs;
  for (unsigned index = 2; index < 32; ++index) {
    if ((open_ & bit(index)) == 0)
      continue;
    if ((out_ & bit(index)) != 0)
      (void)take_back(index);
    m_.template write<std::uint32_t>(0x8 + 4 * (index - 2), 0);
    put_control(index, 0);
  }
  put<buff_status>(open_);
  out_ &= ~open_;
  open_ = stalled_ = 0;
  watch_frames(false);
}

// After a reset of the bus. A setup packet that is there already stays: the host sent it after the
// reset.
template <regs::bus R, regs::bus M>
void usb_controller<R, M>::begin_anew() noexcept {
  using namespace usb_regs;
  put<addr_endp>(0);
  for (const unsigned index : {0u, 1u})
    if ((out_ & bit(index)) != 0)
      (void)take_back(index);
  put<ep_stall_arm>(0);
  close();
  put<buff_status>(~std::uint32_t{0});
  out_ = data1_ = 0;
  address_waits_ = giving_ = asleep_ = false;
  enable_interrupts();
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::send(std::uint8_t endpoint, std::span<const std::byte> bytes) noexcept {
  using namespace usb_regs;
  const unsigned index = index_of(endpoint);
  // It would answer a request that the program has not seen.
  if (index == 0 && setup_waits())
    return;
  const std::size_t size = std::min(bytes.size(), packet);
  for (std::size_t at = 0; at < size; at += 4) {
    std::uint32_t word = 0;
    for (std::size_t n = at; n < std::min(at + 4, size); ++n)
      word |= std::to_integer<std::uint32_t>(bytes[n]) << (8 * (n - at));
    m_.template write<std::uint32_t>(buffer_at(index) + static_cast<std::uint32_t>(at), word);
  }
  hand_over(index, buffer_full | static_cast<std::uint32_t>(size));
  if (index != 0 || give_way(index) || !address_waits_)
    return;
  for (unsigned n = 0; n < address_polls && !setup_waits(); ++n)
    if ((get<buff_status>() & bit(0)) != 0) {
      put<addr_endp>(address_);
      address_waits_ = false;
      return;
    }
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::receive(std::uint8_t endpoint) noexcept {
  if (endpoint == 0 && setup_waits())
    return;
  hand_over(index_of(endpoint), static_cast<std::uint32_t>(packet));
  if (endpoint == 0)
    (void)give_way(1);
}

// Undoes what was just made ready on the control endpoint when a setup packet came at the same
// time: it was for the request before. The host's next token is some microseconds away. The
// packet's flag comes a little after the packet, so this looks several times.
template <regs::bus R, regs::bus M>
bool usb_controller<R, M>::give_way(unsigned index) noexcept {
  using namespace usb_regs;
  bool came = false;
  for (unsigned n = 0; n < overtaken_looks && !came; ++n)
    came = setup_waits();
  if (!came)
    return false;
  put<ep_stall_arm>(0);
  if ((out_ & bit(index)) != 0 && take_back(index))
    out_ &= ~bit(index);
  return true;
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::read(std::uint8_t endpoint, std::span<std::byte> out) noexcept {
  const std::uint32_t from = buffer_at(index_of(endpoint));
  const std::size_t size = std::min(out.size(), packet);
  std::uint32_t word = 0;
  for (std::size_t n = 0; n < size; ++n) {
    if (n % 4 == 0)
      word = m_.template read<std::uint32_t>(from + static_cast<std::uint32_t>(n));
    out[n] = static_cast<std::byte>(word >> (8 * (n % 4)));
  }
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::stall(std::uint8_t endpoint) noexcept {
  using namespace usb_regs;
  const unsigned index = index_of(endpoint);
  if (index < 2 && setup_waits())
    return;
  // A buffer that is out stays filled, and out_ says that it goes on after the halt.
  if ((out_ & bit(index)) != 0)
    (void)take_back(index);
  const std::uint32_t was = control(index);
  put_control(index, was | buffer_stall);
  if (index < 2) {
    out_ &= ~bit(index);
    set_bits<ep_stall_arm>(r_, bit(index));
    (void)give_way(index);
  } else {
    stalled_ |= bit(index);
  }
}

template <regs::bus R, regs::bus M>
void usb_controller<R, M>::unstall(std::uint8_t endpoint) noexcept {
  using namespace usb_regs;
  const unsigned index = index_of(endpoint);
  // One that went at the moment of the halt, or of this, goes to next_event().
  bool goes_on = (out_ & bit(index)) != 0;
  if (goes_on)
    goes_on =
        (stalled_ & bit(index)) != 0 ? (get<buff_status>() & bit(index)) == 0 : take_back(index);
  const std::uint32_t was = control(index) & (buffer_full | buffer_length);
  stalled_ &= ~bit(index);
  data1_ &= ~bit(index);
  if (goes_on)
    hand_over(index, was);
  else
    put_control(index, was);
}

template <regs::bus R, regs::bus M>
bool usb_controller<R, M>::revoke(std::uint8_t endpoint) noexcept {
  const unsigned index = index_of(endpoint);
  if ((out_ & bit(index)) == 0)
    return true;
  if (!take_back(index))
    return false;
  out_ &= ~bit(index);
  return true;
}

// Whether the host may have taken what lay ready for the request before for the answer to this one,
// or the device this one's data for that one's end. The control endpoint has no buffer afterwards.
template <regs::bus R, regs::bus M>
bool usb_controller<R, M>::in_doubt() noexcept {
  using namespace usb_regs;
  // The setup packet is there already: what is still ready can only go to the new request.
  const bool lay_ready = (control(0) & buffer_available) != 0;
  std::uint32_t gone = 0;
  for (const unsigned index : {0u, 1u})
    if ((out_ & bit(index)) != 0 && !take_back(index)) {
      gone |= bit(index);
      // Its flag comes a moment after the buffer, and must not be taken for the next one's.
      for (unsigned n = 0; n < abort_polls && (get<buff_status>() & bit(index)) == 0; ++n) {
      }
    }
  const bool went = (gone & bit(0)) != 0, ended = (gone & bit(1)) != 0;
  const bool data_came = (gone & bit(1)) != 0 && (control(1) & buffer_length) != 0;
  put<buff_status>(bit(0) | bit(1));
  out_ &= ~(bit(0) | bit(1));
  return (went && (lay_ready || (giving_ && !ended))) || data_came;
}

template <regs::bus R, regs::bus M>
usb_device::event usb_controller<R, M>::take_setup() noexcept {
  using namespace usb_regs;
  usb_device::event e{.what = usb_device::happened::setup, .doubtful = in_doubt()};
  put<ep_stall_arm>(0);
  // A newer one can come while this one is read: until two reads are the same and none has come.
  std::array<std::uint32_t, 2> words{};
  bool whole = false;
  for (unsigned tries = 0; tries < 4 && !whole; ++tries) {
    put<sie_status>(status_setup);
    for (const std::uint32_t n : {0u, 1u})
      words[n] = m_.template read<std::uint32_t>(4 * n);
    whole = true;
    for (const std::uint32_t n : {0u, 1u})
      whole = m_.template read<std::uint32_t>(4 * n) == words[n] && whole;
    whole = whole && !setup_waits();
  }
  e.doubtful = e.doubtful || !whole;
  std::array<std::byte, 8> bytes;
  for (std::size_t n = 0; n < bytes.size(); ++n)
    bytes[n] = static_cast<std::byte>(words[n / 4] >> (8 * (n % 4)));
  e.setup = usb::setup_packet::decode(bytes);
  data1_ |= bit(0) | bit(1);
  giving_ = e.setup.in() && e.setup.length != 0;
  address_waits_ = false;
  return e;
}

template <regs::bus R, regs::bus M>
usb_device::event usb_controller<R, M>::finished(unsigned index) noexcept {
  using namespace usb_regs;
  // The flag comes before the chip writes the buffer's control, with the length of what came
  // (12.7.3.8.2, steps 3 and 4). Nothing may be written there before that.
  for (unsigned n = 0; n < settle_polls && (control(index) & buffer_available) != 0; ++n) {
  }
  put<buff_status>(bit(index));
  out_ &= ~bit(index);
  if (index == 0 && address_waits_) {
    put<addr_endp>(address_);
    address_waits_ = false;
  }
  if (index % 2 == 0)
    return {.what = usb_device::happened::sent, .endpoint = endpoint_of(index)};
  return {.what = usb_device::happened::received,
          .endpoint = endpoint_of(index),
          .size = static_cast<std::uint8_t>(
              std::min<std::uint32_t>(control(index) & buffer_length, packet))};
}

template <regs::bus R, regs::bus M>
bool usb_controller<R, M>::sleep_changed(bool sleeps) noexcept {
  using namespace usb_regs;
  const bool told = (get<intr>() & irq_suspend) != 0;
  if (told && !sleep_line_stuck_) {
    put<sie_status>(status_suspended | status_resume);
    // The data sheet says both that this clears it and that it cannot be written.
    sleep_line_stuck_ = (get<intr>() & irq_suspend) != 0;
    enable_interrupts();
  }
  if (sleeps == asleep_)
    return false;
  asleep_ = sleeps;
  enable_interrupts();
  return true;
}

template <regs::bus R, regs::bus M>
usb_device::event usb_controller<R, M>::next_event() noexcept {
  using namespace usb_regs;
  using usb_device::happened;
  // The buffers are read first: one whose flag is seen without a setup packet was used before it.
  const std::uint32_t used = get<buff_status>();
  const std::uint32_t status = get<sie_status>();
  if ((used & ~out_) != 0) // of a buffer that was taken back in the same moment
    put<buff_status>(used & ~out_);
  // First what the host did there before a reset, which ends it, or before a setup packet, which
  // may close these endpoints or begin something new there.
  for (unsigned index = 2; index < 32; ++index)
    if ((used & out_ & bit(index)) != 0)
      return finished(index);
  if ((status & status_reset) != 0) {
    put<sie_status>(status_reset);
    begin_anew();
    return {.what = happened::reset};
  }
  if ((status & status_setup) != 0)
    return take_setup();
  for (const unsigned index : {0u, 1u})
    if ((used & out_ & bit(index)) != 0)
      return finished(index);
  if (sleep_changed((status & status_suspended) != 0))
    return {.what = asleep_ ? happened::asleep : happened::awake};
  if ((watching_ || asleep_) && (get<intr>() & irq_frame) != 0) {
    (void)get<sof_rd>(); // clears it
    if (watching_)
      return {.what = happened::frame};
  }
  return {};
}

} // namespace vtr::rp2350
