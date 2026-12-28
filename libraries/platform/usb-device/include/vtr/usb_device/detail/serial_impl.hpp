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
  asleep_ = dtr_ = port_closed_ = empty_first_ = watching_ = false;
  unheard_ = {};
  tell(detail::listener::sign::reset);
}

template <std::size_t Kept>
void serial<Kept>::asleep(bool is) noexcept {
  asleep_ = is;
  sent_at_ = clock_.now(); // a computer that slept has its time from now on
  tell(detail::listener::sign::slept);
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
    return {.what = reply::kind::take, .room = new_line_};
  case detail::get_line_coding:
    if (!what.in())
      return {};
    return {.what = reply::kind::give, .bytes = line_};
  case detail::set_control_line_state: {
    if (what.in() || what.length != 0)
      return {};
    // Also when it was set already: a port that is closed may leave it so, and this is another
    // program.
    if ((what.value & 1) != 0) {
      reader_came(cable);
      tell(dtr_ ? detail::listener::sign::again : detail::listener::sign::opened);
      dtr_ = true;
    } else if (dtr_) {
      reader_left(cable);
      port_closed_ = true;
      dtr_ = false;
      unheard_ = {}; // whoever typed it is gone, and it may have been an echo
      early_ = 0;
      lay_at_ = clock_.now();
      tell(detail::listener::sign::closed);
    }
    return {.what = reply::kind::done};
  }
  default:
    return {};
  }
}

// By DTR, or since the empty packet was taken. The pause begins with the later of the two.
template <std::size_t Kept>
void serial<Kept>::reader_came(auto& cable) noexcept {
  take_back(cable);
  ready_at_ = clock_.now() + opening;
  reader_ = reader::opening;
  port_closed_ = false;
}

template <std::size_t Kept>
void serial<Kept>::reader_left(auto& cable) noexcept {
  take_back(cable);
  reader_ = reader::away;
}

// Nothing lies ready for a computer any more. A packet that has gone tells so with `sent`.
template <std::size_t Kept>
void serial<Kept>::take_back(auto& cable) noexcept {
  if (flying_ != packet::none && cable.revoke(detail::serial_in)) {
    empty_first_ = true; // the computer may have it all the same, when its ACK was lost
    came_back();
  }
}

// The empty packet, while nobody was there.
template <std::size_t Kept>
void serial<Kept>::taken(auto& cable) noexcept {
  const time::instant now = clock_.now();
  if (port_closed_ && now - sent_at_ < opening) { // by a read that the closed port left behind
    ++early_;
    lay_at_ = now + opening;
    return;
  }
  reader_came(cable);
  if (!dtr_) // one that DTR told of was only slow
    tell(detail::listener::sign::came);
}

template <std::size_t Kept>
void serial<Kept>::sent(auto& cable, std::uint8_t endpoint) noexcept {
  if (endpoint != detail::serial_in)
    return;
  const packet what = flying_;
  flying_ = packet::none;
  if (what == packet::knock) {
    if (reader_ == reader::away)
      taken(cable);
    return;
  }
  if (what == packet::ask && reader_ == reader::there) { // and not one who came meanwhile
    listener_->asked_behind = head_;
    tell(detail::listener::sign::asked);
  }
  if (what == packet::none || what == packet::ask)
    return;
  in_a_line_ = flying_in_a_line_;
  if (what == packet::first) // unless they were taken back meanwhile
    first_.remove_prefix(std::min<std::size_t>(flying_size_, first_.size()));
  if (what == packet::text && !dropped_)
    head_ += flying_size_;
}

template <std::size_t Kept>
void serial<Kept>::received(auto& cable, std::uint8_t endpoint, std::uint8_t size) noexcept {
  if (endpoint != detail::serial_out)
    return;
  if (size != 0) {
    if (listener_ != nullptr) {
      listener_->waits = size;
      return;
    }
    std::array<char, packet_bytes> bytes{};
    cable.read(detail::serial_out, std::as_writable_bytes(std::span(bytes).first(size)));
    const char last = bytes[size - 1];
    unheard_ = {.any = true, .cut = last != '\n' && last != '\r', .cr = last == '\r'};
  }
  cable.receive(detail::serial_out);
}

// A computer that has taken nothing for a while has the port open all the same, when DTR says so.
template <std::size_t Kept>
auto serial<Kept>::hear_with(detail::listener& who) noexcept -> unheard {
  listener_ = &who;
  if (reader_ != reader::away || dtr_)
    tell(detail::listener::sign::there);
  return unheard_;
}

template <std::size_t Kept>
bool serial<Kept>::said_since(std::uint32_t from) const noexcept {
  if (head_ - from >= long_enough)
    return true;
  for (count n = from; n != head_; ++n)
    if (kept_[n % Kept] == '\n')
      return true;
  return false;
}

template <std::size_t Kept>
bool serial<Kept>::said(std::uint32_t from, std::string_view heard, bool ended,
                        bool anew) const noexcept {
  if (ended && heard.ends_with("^M")) // the carriage return, as Linux shows it without icrnl
    heard.remove_suffix(2);
  const count oldest = tail_ > Kept ? tail_ - static_cast<count>(Kept) : 0;
  const auto line_begins = [&](count at) { return at == oldest || kept_[(at - 1) % Kept] == '\n'; };
  // From the end of `heard` and of what was said before `end` back to where one of them begins.
  const auto same = [&](count end) {
    std::size_t left = heard.size();
    count at = end;
    for (; left != 0 && !line_begins(at); --at) {
      const char said = kept_[(at - 1) % Kept];
      const bool control = static_cast<unsigned char>(said) < ' ' || said == '\x7f';
      if (heard[left - 1] == said)
        --left;
      else if (control && left > 1 && heard[left - 2] == '^' &&
               heard[left - 1] == static_cast<char>(said ^ 0x40))
        left -= 2;
      else // the program's words behind half a line, here and there another
        return ended && end - at >= long_enough && kept_[end % Kept] == '\r';
    }
    const std::size_t much = end - at;
    if (heard.empty())
      return anew;
    if (much == 0 || (!ended && much < long_enough))
      return false;
    const bool whole = line_begins(at);
    while (end != head_ && kept_[end % Kept] != '\r' && kept_[end % Kept] != shown_end)
      ++end;
    if (end == head_ || kept_[end % Kept] == '\r') // the program's
      return true;
    // It was typed, and so may the next be that ends in the same few letters, as those of a paste.
    return much >= long_enough || (left == 0 && (anew || whole));
  };
  for (count end = head_ - from < head_ - oldest ? from : oldest; end != head_; ++end) {
    const char next = kept_[end % Kept];
    if ((!ended || next == '\r' || next == shown_end) && same(end))
      return true;
  }
  return !ended && same(head_); // up to where the computer has read
}

template <std::size_t Kept>
void serial<Kept>::go_on(auto& cable) noexcept {
  if (reader_ == reader::opening && clock_.now() >= ready_at_)
    reader_ = reader::there;
  // Nobody takes it. Whoever does later is to have the pause first, so an empty packet goes in its
  // place.
  if (reader_ == reader::there && flying_ != packet::none && !asleep_ &&
      clock_.now() - sent_at_ >= taken_within)
    reader_left(cable);
  if (flying_ == packet::none)
    send_next(cable);
  // Each millisecond while time matters: for the pause, for a packet that nobody takes, for the
  // next empty one, and for who listens.
  const bool watch = reader_ == reader::opening ||
                     (reader_ == reader::there && flying_ != packet::none) ||
                     (reader_ == reader::away && flying_ == packet::none && may_come()) ||
                     (listener_ != nullptr && listener_->needs_time);
  if (watch != watching_)
    cable.watch_frames(watch);
  watching_ = watch;
}

template <std::size_t Kept>
void serial<Kept>::send_next(auto& cable) noexcept {
  if (reader_ == reader::opening)
    return;
  if (reader_ == reader::away && (!may_come() || (port_closed_ && clock_.now() < lay_at_)))
    return;
  if (reader_ == reader::away || empty_first_) {
    empty_first_ = false;
    flying_ = packet::knock;
    cable.send(detail::serial_in, {});
  } else if (listener_ != nullptr && listener_->to_ask) {
    flying_ = packet::ask;
    cable.send(detail::serial_in, std::as_bytes(std::span(question)));
  } else if (!first_.empty()) {
    send_first(cable);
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

template <std::size_t Kept>
void serial<Kept>::send_first(auto& cable) noexcept {
  const std::string_view piece = first_.substr(0, packet_bytes - 1);
  flying_size_ = static_cast<std::uint8_t>(piece.size());
  flying_in_a_line_ = piece.back() != '\n';
  flying_ = packet::first;
  cable.send(detail::serial_in, std::as_bytes(std::span(piece)));
}

// One byte less than a packet has room for: a computer gives its program what has come when a
// packet is not full, and else waits for more.
template <std::size_t Kept>
void serial<Kept>::send_text(auto& cable) noexcept {
  std::array<char, packet_bytes - 1> piece;
  const std::size_t much = std::min(size(), piece.size());
  for (std::size_t n = 0; n < much; ++n) {
    const char c = kept_[static_cast<count>(head_ + n) % Kept];
    piece[n] = c == shown_end ? '\r' : c;
  }
  flying_size_ = static_cast<std::uint8_t>(much);
  dropped_ = false;
  flying_in_a_line_ = piece[much - 1] != '\n';
  flying_ = packet::text;
  cable.send(detail::serial_in, std::as_bytes(std::span(piece).first(much)));
}

} // namespace vtr::usb_device
