// The bodies of serial.hpp.
#pragma once

#include <algorithm>
#include <vtr/usb_device/serial.hpp>

namespace vtr::usb_device {

template <std::size_t Kept>
const char* serial<Kept>::text(std::uint8_t which) const noexcept {
  switch (which) {
  case maker_text:
    return who_.maker;
  case name_text:
    return who_.name;
  case serial_text:
    return who_.serial;
  default:
    return nullptr;
  }
}

template <std::size_t Kept>
void serial<Kept>::add(std::string_view text) noexcept {
  for (const char c : text) {
    if (c == '\n')
      put('\r');
    put(c);
  }
}

template <std::size_t Kept>
void serial<Kept>::put(char c) noexcept {
  if (size() == Kept)
    drop_line();
  kept_[tail_ % Kept] = c;
  ++tail_;
}

// The oldest line goes, or a piece of one that is long. What the flying packet has goes with it as
// far as the ring is concerned, and is not missing: the computer may still take it.
template <std::size_t Kept>
void serial<Kept>::drop_line() noexcept {
  constexpr unsigned most = 128;
  if (flying_ == packet::text && !dropped_) {
    head_ += flying_size_;
    dropped_ = true;
  }
  for (unsigned n = 0; n < most && head_ != tail_; ++n) {
    ++missing_;
    if (kept_[head_++ % Kept] == '\n')
      break;
  }
}

template <std::size_t Kept>
void serial<Kept>::open(auto& cable) noexcept {
  cable.open(detail::serial_notes, usb::transfer_type::interrupt);
  cable.open(detail::serial_in, usb::transfer_type::bulk);
  cable.open(detail::serial_out, usb::transfer_type::bulk);
  cable.receive(detail::serial_out);
}

// The host has reset the bus or chosen no configuration: the controller has nothing any more.
template <std::size_t Kept>
void serial<Kept>::close() noexcept {
  came_back();
  reader_ = reader::away;
  asleep_ = dtr_ = false;
}

// The flying packet will not be taken. Its text is still in the ring, but for what was dropped.
template <std::size_t Kept>
void serial<Kept>::came_back() noexcept {
  if (flying_ == packet::text && dropped_)
    missing_ += flying_size_;
  if (flying_ == packet::note)
    missing_ += noted_;
  flying_ = packet::none;
}

template <std::size_t Kept>
reply serial<Kept>::request(auto& cable, const usb::setup_packet& what) noexcept {
  constexpr unsigned recipient = 0x1f;
  if ((what.request_type & recipient) != usb::request_type::to_interface || what.index != 0)
    return {};
  switch (what.request) {
  case detail::set_line_coding:
    if (what.in() || what.length != line_.size())
      return {};
    return {.what = reply::kind::take, .room = line_};
  case detail::get_line_coding:
    if (!what.in())
      return {};
    return {.what = reply::kind::give, .bytes = line_};
  case detail::set_control_line_state: {
    if (what.in() || what.length != 0)
      return {};
    const bool dtr = (what.value & 1) != 0;
    if (dtr && !dtr_)
      reader_came(cable);
    if (!dtr && dtr_)
      reader_left(cable);
    dtr_ = dtr;
    return {.what = reply::kind::done};
  }
  default:
    return {};
  }
}

// By DTR, or since the empty packet was taken; whichever is later counts.
template <std::size_t Kept>
void serial<Kept>::reader_came(auto& cable) noexcept {
  if (reader_ == reader::there)
    return;
  ready_at_ = clock_.now() + opening;
  if (flying_ == packet::knock)
    return; // until that is taken nobody reads
  reader_ = reader::opening;
  cable.watch_frames(true);
}

template <std::size_t Kept>
void serial<Kept>::reader_left(auto& cable) noexcept {
  // One that has gone tells so with `sent`.
  if (flying_ != packet::none && flying_ != packet::knock && cable.revoke(detail::serial_in))
    came_back();
  if (reader_ == reader::opening)
    cable.watch_frames(false);
  reader_ = reader::away;
}

template <std::size_t Kept>
void serial<Kept>::sent(auto& cable, std::uint8_t endpoint) noexcept {
  if (endpoint != detail::serial_in)
    return;
  const packet what = flying_;
  flying_ = packet::none;
  if (what == packet::knock) {
    if (reader_ == reader::away)
      reader_came(cable);
    return;
  }
  if (what == packet::none)
    return;
  in_a_line_ = flying_in_a_line_;
  if (what == packet::text && !dropped_)
    head_ += flying_size_;
  // It lay here for long, and is taken now: another reader has come, and DTR did not say so.
  if (reader_ == reader::there && clock_.now() - sent_at_ > opening * 10) {
    reader_ = reader::away;
    reader_came(cable);
  }
}

template <std::size_t Kept>
void serial<Kept>::received(auto& cable, std::uint8_t endpoint, std::uint8_t) noexcept {
  if (endpoint == detail::serial_out)
    cable.receive(detail::serial_out);
}

template <std::size_t Kept>
void serial<Kept>::go_on(auto& cable) noexcept {
  if (reader_ == reader::opening && clock_.now() >= ready_at_) {
    reader_ = reader::there;
    cable.watch_frames(false);
  }
  if (flying_ != packet::none || reader_ == reader::opening)
    return;
  if (reader_ == reader::away) {
    flying_ = packet::knock;
    cable.send(detail::serial_in, {});
  } else if (missing_ != 0) {
    send_note(cable);
  } else if (head_ != tail_) {
    send_text(cable);
  } else {
    return;
  }
  sent_at_ = clock_.now();
}

template <std::size_t Kept>
void serial<Kept>::send_note(auto& cable) noexcept {
  std::array<char, packet_bytes> line;
  std::size_t at = 0;
  const auto say = [&](std::string_view text) {
    for (const char c : text)
      line[at++] = c;
  };
  std::array<char, 10> digits;
  std::size_t first = digits.size();
  for (std::uint32_t left = missing_; left != 0; left /= 10)
    digits[--first] = static_cast<char>('0' + left % 10);
  say(in_a_line_ ? "\r\n[" : "[");
  flying_in_a_line_ = false;
  say({&digits[first], digits.size() - first});
  say(missing_ == 1 ? " character is missing here]\r\n" : " characters are missing here]\r\n");
  noted_ = missing_;
  missing_ = 0;
  flying_ = packet::note;
  cable.send(detail::serial_in, std::as_bytes(std::span(line).first(at)));
}

// One byte less than a packet has room for: a computer gives its program what has come when a
// packet is not full, and else waits for more.
template <std::size_t Kept>
void serial<Kept>::send_text(auto& cable) noexcept {
  std::array<char, packet_bytes - 1> piece;
  const std::size_t much = std::min(size(), piece.size());
  for (std::size_t n = 0; n < much; ++n)
    piece[n] = kept_[static_cast<count>(head_ + n) % Kept];
  flying_size_ = static_cast<std::uint8_t>(much);
  dropped_ = false;
  flying_in_a_line_ = piece[much - 1] != '\n';
  flying_ = packet::text;
  cable.send(detail::serial_in, std::as_bytes(std::span(piece).first(much)));
}

} // namespace vtr::usb_device
