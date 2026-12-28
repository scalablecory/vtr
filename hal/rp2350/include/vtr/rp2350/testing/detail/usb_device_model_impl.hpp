// The bodies of usb_device_model.hpp. The numbers are those of the data sheet's tables 1303
// to 1339.
#pragma once

#include <algorithm>
#include <vtr/rp2350/testing/usb_device_model.hpp>

namespace vtr::rp2350::testing {

namespace usb_bits {
// Buffer control (table 1305), buffer 0's half.
inline constexpr std::uint32_t full = 1u << 15, data1 = 1u << 13, stall = 1u << 11,
                               available = 1u << 10, length = 0x3ff;
// SIE_STATUS (table 1313) and INTR (table 1329).
inline constexpr std::uint32_t sequence_error = 1u << 31, status_reset = 1u << 19,
                               setup_received = 1u << 17, status_connected = 1u << 16,
                               status_suspended = 1u << 4, vbus = 1u << 0;
inline constexpr std::uint32_t irq_frame = 1u << 17, irq_setup = 1u << 16, irq_suspend = 1u << 14,
                               irq_reset = 1u << 12, irq_buffer = 1u << 4;
} // namespace usb_bits

inline void usb_device_model::compute(std::uint64_t cycles) {
  cycles_ += cycles;
  const std::uint64_t ticks = cycles_ * 48 / 150;
  const std::uint64_t much = ticks - passed_;
  passed_ = ticks;
  if (cable_ != nullptr && much != 0)
    cable_->pass(much);
}

inline void usb_device_model::hold_in_reset(bool held) {
  if (held_ && !held) {
    address_ = status_ = buffers_ = abort_ = abort_done_ = stall_arm_ = power_ = inte_ = frame_ = 0;
    main_ = 0x4;   // PHY_ISO
    sie_ = 0x8000; // PULLDOWN_EN
    muxing_ = 1;   // TO_PHY
    suspended_ = suspend_changed_ = frame_came_ = false;
    quiet_ = 0;
    std::uint32_t noise = 0x9e3779b9;
    for (std::uint8_t& byte : memory_) {
      noise = noise * 1664525 + 1013904223;
      byte = static_cast<std::uint8_t>(noise >> 24);
    }
  }
  if (held) {
    pending_.clear();
    running_ = aborted_running_ = nobody;
  }
  held_ = held;
}

inline std::uint32_t usb_device_model::peek_memory(std::uint32_t offset) const noexcept {
  return half(offset) | half(offset + 2) << 16;
}
inline std::uint32_t usb_device_model::half(std::uint32_t offset) const noexcept {
  return memory_[offset] | static_cast<std::uint32_t>(memory_[offset + 1]) << 8;
}
inline void usb_device_model::set_half(std::uint32_t offset, std::uint32_t value) noexcept {
  memory_[offset] = static_cast<std::uint8_t>(value);
  memory_[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

inline std::uint32_t usb_device_model::raised() const noexcept {
  if (held_)
    return 0;
  using namespace usb_bits;
  return (frame_came_ ? irq_frame : 0) | ((status_ & setup_received) != 0 ? irq_setup : 0) |
         (suspend_changed_ ? irq_suspend : 0) | ((status_ & status_reset) != 0 ? irq_reset : 0) |
         (buffers_ != 0 ? irq_buffer : 0);
}

inline std::uint32_t usb_device_model::read_register(std::uint32_t offset, std::size_t size) {
  compute(read_cycles);
  if (held_ || size != 4 || offset >= 0x1000) {
    complain("a read of a register that is in reset, by a part of a word, or of an alias");
    return 0;
  }
  switch (offset) {
  case 0x00:
    return address_;
  case 0x40:
    return main_;
  case 0x48:
    frame_came_ = false;
    return frame_;
  case 0x4c:
    return sie_;
  case 0x50:
    return status_ | (suspended_ ? usb_bits::status_suspended : 0) |
           (attached() ? usb_bits::status_connected | usb_bits::vbus : 0);
  case 0x58:
    return buffers_;
  case 0x60:
    return abort_;
  case 0x64:
    return abort_done_;
  case 0x68:
    return stall_arm_;
  case 0x74:
    return muxing_;
  case 0x78:
    return power_;
  case 0x8c:
    return raised();
  case 0x90:
    return inte_;
  case 0x98:
    return raised() & inte_;
  default:
    complain("a read of the register at " + std::to_string(offset) + ", which the model lacks");
    return 0;
  }
}

inline void usb_device_model::write_register(std::uint32_t offset, std::size_t size,
                                             std::uint32_t value) {
  compute(write_cycles);
  const std::uint32_t at = offset & 0xfff, how = offset & 0x3000;
  if (held_ || size != 4 || offset >= 0x4000)
    return complain("a write to a register that is in reset, or by a part of a word");
  // Write one to clear: an alias would clear what was not meant.
  if (at == 0x50 || at == 0x58 || at == 0x64) {
    if (how != 0 && how != 0x3000)
      complain("a set or XOR alias of a register that is cleared by ones");
    if (at == 0x50) {
      status_ &= ~(value & 0xffee1801); // those that are not read only
      if ((value & usb_bits::status_suspended) != 0 && !suspend_sticks)
        suspend_changed_ = false;
    } else {
      (at == 0x58 ? buffers_ : abort_done_) &= ~value;
    }
    return;
  }
  std::uint32_t* const to = at == 0x00   ? &address_
                            : at == 0x40 ? &main_
                            : at == 0x4c ? &sie_
                            : at == 0x60 ? &abort_
                            : at == 0x68 ? &stall_arm_
                            : at == 0x74 ? &muxing_
                            : at == 0x78 ? &power_
                            : at == 0x90 ? &inte_
                                         : nullptr;
  if (to == nullptr)
    return complain("a write to the register at " + std::to_string(at) + ", which the model lacks");
  const std::uint32_t before = *to;
  *to = how == 0x1000   ? before ^ value
        : how == 0x2000 ? before | value
        : how == 0x3000 ? before & ~value
                        : value;
  if (at == 0x60)
    for (unsigned index = 0; index < 32; ++index)
      if (((*to & ~before) >> index & 1) != 0 && !abort_never_ends) {
        if (running_ == index)
          aborted_running_ = index;
        else
          schedule(later::kind::abort_done, abort_ticks, index, 0);
      }
  if (attached() && (sie_ & 0x8000) != 0)
    complain("the pull-up of a device beside the pull-down of a host");
}

inline std::uint32_t usb_device_model::read_memory(std::uint32_t offset, std::size_t size) {
  compute(read_cycles);
  if (held_ || offset + size > memory_.size() || offset % size != 0 || size > 4) {
    complain("a read of the memory in reset, beside it, or off its alignment");
    return 0;
  }
  std::uint32_t value = 0;
  for (std::size_t n = 0; n < size; ++n)
    value |= static_cast<std::uint32_t>(memory_[offset + n]) << (8 * n);
  return value;
}

inline void usb_device_model::write_memory(std::uint32_t offset, std::size_t size,
                                           std::uint32_t value) {
  compute(write_cycles);
  if (held_ || offset + size > memory_.size() || offset % size != 0 || size > 4)
    return complain("a write to the memory in reset, beside it (it has no aliases), or off its "
                    "alignment");
  const std::uint32_t word = offset & ~3u, before = peek_memory(word);
  // Not of EP0 OUT (1), which shares its buffer with EP0 IN: the empty packet that it waits for
  // while data go to the host writes nothing there.
  for (unsigned index = 0; index < 32; ++index)
    if (offset >= 0x100 && index != 1 && enabled(index) &&
        (half(control_of(index)) & usb_bits::available) != 0 && offset - buffer_of(index) < 64 &&
        ((abort_ & abort_done_) >> index & 1) == 0)
      complain("a buffer written while the controller has it");
  const unsigned closes = word / 4; // the endpoint control of buffer 2 is at 0x8
  const bool had = offset >= 0x8 && offset < 0x80 && enabled(closes) &&
                   (half(control_of(closes)) & usb_bits::available) != 0 &&
                   ((abort_ & abort_done_) >> closes & 1) == 0;
  for (std::size_t n = 0; n < size; ++n)
    memory_[offset + n] = static_cast<std::uint8_t>(value >> (8 * n));
  if (had && !enabled(closes))
    complain("an endpoint closed while the controller has its buffer");
  if (offset >= 0x80 && offset < 0x100)
    check_buffer_control(word, before, peek_memory(word));
}

inline void usb_device_model::check_buffer_control(std::uint32_t word, std::uint32_t before,
                                                   std::uint32_t after) {
  using namespace usb_bits;
  const unsigned index = (word - 0x80) / 4;
  const std::uint32_t risen = after & ~before & (available | stall);
  constexpr std::uint64_t one_tick = 4; // 150 / 48, rounded up
  if (enabled(index) && (before & available) != 0 && ((abort_ & abort_done_) >> index & 1) == 0)
    complain("a buffer control written while the controller has the buffer");
  if (risen != 0 && ((before ^ after) & ~(available | stall)) != 0)
    complain("the available or stall bit in one write with the rest");
  if (risen != 0 && cycles_ - written_[index] < one_tick)
    complain("the available or stall bit too soon after the rest");
  written_[index] = cycles_;
}

inline std::uint32_t usb_device_model::buffer_of(unsigned index) const noexcept {
  // EP0's is fixed; the others name theirs in bits 15:6 of the endpoint control (table 1304).
  return index < 2 ? 0x100 : peek_memory(0x8 + 4 * (index - 2)) & 0xffc0;
}
inline bool usb_device_model::enabled(unsigned index) const noexcept {
  return (main_ & 1) != 0 && (index < 2 || (peek_memory(0x8 + 4 * (index - 2)) >> 31) != 0);
}

inline bool usb_device_model::attached() const noexcept {
  constexpr std::uint32_t pull_up = 1u << 16, forced_vbus = 0xc;
  return !held_ && (main_ & 0x7) == 0x1 && (sie_ & pull_up) != 0 && (muxing_ & 1) != 0 &&
         (power_ & forced_vbus) == forced_vbus;
}

inline void usb_device_model::schedule(later::kind what, std::uint64_t ticks, std::uint32_t at,
                                       std::uint32_t value) {
  pending_.push_back({what, now_ + ticks, at, value});
}

inline void usb_device_model::happen(const later& one) {
  switch (one.what) {
  case later::kind::setup_word:
    set_half(one.at, one.value);
    set_half(one.at + 2, one.value >> 16);
    return;
  case later::kind::setup_flag:
    status_ |= usb_bits::setup_received;
    return;
  case later::kind::buffer_flag:
    buffers_ |= 1u << one.at;
    return;
  case later::kind::reset_flag:
    status_ |= usb_bits::status_reset;
    if (reset_clears_address)
      address_ = 0;
    return;
  case later::kind::buffer_control:
    set_half(control_of(one.at), one.value);
    return;
  case later::kind::abort_done:
    // "Set once an endpoint is idle" (table 1318): not before its buffer's control is written.
    for (const later& other : pending_)
      if (other.what == later::kind::buffer_control && other.at == one.at)
        return schedule(one.what, other.due - now_, one.at, 0);
    if (abort_done_stays || (abort_ >> one.at & 1) != 0)
      abort_done_ |= 1u << one.at;
    return;
  }
}

inline void usb_device_model::pass(std::uint64_t ticks) noexcept {
  const std::uint64_t end = now_ + ticks;
  while (true) {
    const auto first =
        std::min_element(pending_.begin(), pending_.end(),
                         [](const later& a, const later& b) { return a.due < b.due; });
    if (first == pending_.end() || first->due > end)
      break;
    const later one = *first;
    pending_.erase(first);
    now_ = std::max(now_, one.due);
    happen(one);
  }
  now_ = end;
  quiet_ += ticks;
  if (running_ != nobody && now_ - since_ > longest)
    ended();
  // 7.1.7.6 of USB 2.0: a bus that is idle for 3 ms sleeps.
  if (!held_ && attached() && !suspended_ && quiet_ >= 3 * usb_device::testing::ticks_per_ms)
    suspended_ = suspend_changed_ = true;
}

inline void usb_device_model::ended() noexcept {
  running_ = nobody;
  if (aborted_running_ != nobody)
    schedule(later::kind::abort_done, abort_ticks, std::exchange(aborted_running_, nobody), 0);
}

inline void usb_device_model::bus_reset(bool on) noexcept {
  ended();
  if (!on || held_)
    return;
  quiet_ = 0;
  suspend_changed_ = suspend_changed_ || suspended_;
  suspended_ = false;
  // 2.5 us of both lines low are a reset (USB 2.0, 7.1.7.5).
  schedule(later::kind::reset_flag, 120, 0, 0);
}

inline void usb_device_model::frame(std::uint16_t number) noexcept {
  if (held_)
    return;
  quiet_ = 0;
  frame_ = number;
  frame_came_ = true;
  suspend_changed_ = suspend_changed_ || suspended_;
  suspended_ = false;
}

inline usb_device::testing::answer
usb_device_model::arrived(usb_device::testing::token what, std::uint8_t address,
                          std::uint8_t endpoint, usb_device::testing::payload& reply) noexcept {
  using enum usb_device::testing::answer;
  ended();
  token_ = what;
  if (held_ || address != (address_ & 0x7f))
    return none;
  const bool in = what == usb_device::testing::token::in;
  const unsigned index = index_of(endpoint, in);
  if (!enabled(index))
    return none;
  since_ = now_;
  if (!in) {
    running_ = index;
    return ack;
  }
  const std::uint32_t control = half(control_of(index));
  const bool aborted = (abort_ >> index & 1) != 0;
  if (!aborted && (control & usb_bits::stall) != 0 && (index > 1 || (stall_arm_ & 1) != 0))
    return stall;
  if (aborted || (control & usb_bits::available) == 0 || (control & usb_bits::full) == 0)
    return nak;
  running_ = index;
  const std::uint32_t from = buffer_of(index);
  reply.data1 = (control & usb_bits::data1) != 0;
  reply.size = std::min<std::size_t>(control & usb_bits::length, reply.bytes.size());
  for (std::size_t n = 0; n < reply.size; ++n)
    reply.bytes[n] = std::byte{memory_[(from + n) % memory_.size()]};
  return data;
}

inline usb_device::testing::answer
usb_device_model::data(const usb_device::testing::payload& packet) noexcept {
  using enum usb_device::testing::answer;
  const unsigned index = running_;
  if (index == nobody)
    return none;
  const bool stopped =
      (abort_ >> index & 1) != 0 && (abort_stops_data || aborted_running_ != index);
  ended();
  if (token_ == usb_device::testing::token::setup) {
    if (packet.size != 8)
      return none;
    stall_arm_ = 0;
    std::array<std::uint32_t, 2> words{};
    for (std::size_t n = 0; n < 8; ++n)
      words[n / 4] |= std::to_integer<std::uint32_t>(packet.bytes[n]) << (8 * (n % 4));
    schedule(later::kind::setup_word, 1, 0, words[0]);
    schedule(later::kind::setup_word, 1 + setup_ticks, 4, words[1]);
    schedule(later::kind::setup_flag, 1 + 2 * setup_ticks, 0, 0);
    return ack;
  }
  const std::uint32_t control = half(control_of(index));
  if (stopped)
    return nak;
  if ((control & usb_bits::stall) != 0 && (index > 1 || (stall_arm_ & 2) != 0))
    return stall;
  if ((control & usb_bits::available) == 0 || (control & usb_bits::full) != 0)
    return nak;
  if (packet.data1 != ((control & usb_bits::data1) != 0)) {
    status_ |= usb_bits::sequence_error;
    return acknowledges_repeats ? ack : none;
  }
  if (packet.size > (control & usb_bits::length))
    complain("a packet that is longer than the length of its buffer");
  const std::uint32_t to = buffer_of(index);
  for (std::size_t n = 0; n < packet.size; ++n)
    memory_[(to + n) % memory_.size()] = std::to_integer<std::uint8_t>(packet.bytes[n]);
  finish(index,
         usb_bits::full | (control & usb_bits::data1) | static_cast<std::uint32_t>(packet.size));
  return ack;
}

inline void usb_device_model::answered(bool acknowledged) noexcept {
  if (running_ != nobody && acknowledged) {
    const std::uint32_t control = half(control_of(running_));
    finish(running_, control & (usb_bits::data1 | usb_bits::length));
  }
  ended();
}

// The status phase (12.7.3.8.2): the flag comes (step 3), and then the buffer's control is written
// back (step 4).
inline void usb_device_model::finish(unsigned index, std::uint32_t control) noexcept {
  const bool told = index < 2 ? (sie_ >> 29 & 1) != 0 // EP0_INT_1BUF
                              : (peek_memory(0x8 + 4 * (index - 2)) >> 29 & 1) != 0;
  if (told)
    schedule(later::kind::buffer_flag, flag_ticks, index, 0);
  schedule(later::kind::buffer_control, flag_ticks + control_ticks, index, control);
}

} // namespace vtr::rp2350::testing
