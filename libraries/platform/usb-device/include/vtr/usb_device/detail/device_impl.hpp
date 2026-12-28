// The bodies of device.hpp.
#pragma once

#include <algorithm>
#include <vtr/usb_device/device.hpp>

namespace vtr::usb_device {

inline constexpr std::uint8_t control_in = 0x80, control_out = 0x00;

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::disconnect() noexcept {
  cable_->connect(false);
  cable_->close();
  leave_configuration();
  stage_ = stage::away;
  step_ = step::idle;
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::poll() noexcept {
  bool any = false;
  // A host has one request and one packet for each endpoint at a time, so few events come at once.
  // The bound is for a controller that tells one for ever.
  for (unsigned left = 64; left != 0; --left) {
    const event e = cable_->next_event();
    if (e.what == happened::none)
      break;
    any = true;
    take(e);
  }
  if (stage_ == stage::configured)
    function_->go_on(*cable_);
  return any;
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::take(const event& e) noexcept {
  switch (e.what) {
  case happened::none:
  case happened::frame:
    return;
  case happened::reset:
    leave_configuration();
    stage_ = stage::met;
    step_ = step::idle;
    asleep_ = false;
    return;
  case happened::asleep:
  case happened::awake:
    asleep_ = e.what == happened::asleep;
    if (stage_ == stage::configured)
      function_->asleep(asleep_);
    return;
  case happened::setup:
    return answer(e);
  case happened::sent:
    if (e.endpoint != control_in) {
      if (stage_ == stage::configured)
        function_->sent(*cable_, e.endpoint);
    } else if (step_ == step::giving) {
      give_more();
    } else if (step_ == step::ending) {
      step_ = step::idle;
    }
    return;
  case happened::received:
    if (e.endpoint == control_out)
      return taken(e.size);
    if (stage_ == stage::configured)
      function_->received(*cable_, e.endpoint, e.size);
    return;
  }
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::leave_configuration() noexcept {
  if (stage_ == stage::configured)
    function_->close();
  halted_ = 0;
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::answer(const event& e) noexcept {
  setup_ = e.setup;
  step_ = step::idle;
  done_ = 0;
  // Without data the host may already hold this request for done: it took an old packet for the
  // empty one, and no refusal would reach it. Doing what it asked is right in both cases.
  const bool in_doubt = e.doubtful && setup_.length != 0;
  // A host that has no answer resets first, so a request before that comes from no host.
  if (in_doubt || stage_ == stage::away)
    return refuse();
  if ((setup_.request_type & 0x60) == usb::request_type::standard) {
    if (!standard())
      refuse();
  } else {
    ask_function();
  }
}

// Until the next setup packet, which clears it (8.5.3.4).
template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::refuse() noexcept {
  step_ = step::idle;
  cable_->stall(control_in);
  cable_->stall(control_out);
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::finish() noexcept {
  step_ = step::ending;
  cable_->send(control_in, {});
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::ask_function() noexcept {
  // Vendor requests and the reserved type are nobody's.
  if ((setup_.request_type & 0x60) != usb::request_type::class_ || stage_ != stage::configured)
    return refuse();
  const reply said = function_->request(*cable_, setup_);
  switch (said.what) {
  case reply::kind::refuse:
    return refuse();
  case reply::kind::done:
    return setup_.length == 0 ? finish() : refuse();
  case reply::kind::give:
    return setup_.in() ? give({.bytes = said.bytes, .size = said.bytes.size()}) : refuse();
  case reply::kind::take:
    if (setup_.in() || setup_.length == 0 || said.room.size() < setup_.length)
      return refuse();
    room_ = said.room.first(setup_.length);
    step_ = step::taking;
    return cable_->receive(control_out);
  }
}

// A packet from the host on the control endpoint: a part of its data, or the empty one that ends a
// request that gave it some. The host may send that before it has all (8.5.3).
template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::taken(std::uint8_t size) noexcept {
  if (step_ == step::giving || step_ == step::given) {
    if (step_ == step::giving) // a packet is still out, for nobody
      (void)cable_->revoke(control_in);
    step_ = step::idle;
    return;
  }
  if (step_ != step::taking)
    return;
  std::array<std::byte, packet_bytes> packet{};
  const auto came = std::span(packet).first(std::min<std::size_t>(size, packet.size()));
  cable_->read(control_out, came);
  if (came.size() > room_.size() - done_)
    return refuse();
  std::copy(came.begin(), came.end(), room_.begin() + static_cast<std::ptrdiff_t>(done_));
  done_ += came.size();
  if (done_ == room_.size()) {
    function_->accepted(*cable_, setup_);
    return finish();
  }
  // A short packet is the end of the data, and there should have been more.
  if (came.size() < packet_bytes)
    return refuse();
  cable_->receive(control_out);
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
std::byte device<C, F>::source::at(std::size_t n) const noexcept {
  if (text == nullptr)
    return bytes[n];
  // A string descriptor (9.6.7): its length, its type, and two bytes for each character.
  if (n < 2)
    return n == 0 ? static_cast<std::byte>(size) : std::byte{usb::descriptor::string};
  return n % 2 == 0 ? static_cast<std::byte>(text[n / 2 - 1]) : std::byte{};
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::give(const source& what) noexcept {
  if (setup_.length == 0) // the host wants none of it
    return finish();
  source_ = what;
  step_ = step::giving;
  last_ = false;
  cable_->receive(control_out);
  give_more();
}

// The next packet. The data end with one that is shorter than the others, which may be empty,
// unless the host has all that it asked for (5.5.3).
template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::give_more() noexcept {
  if (last_) {
    step_ = step::given;
    return;
  }
  const std::size_t all = std::min<std::size_t>(source_.size, setup_.length);
  std::array<std::byte, packet_bytes> packet;
  const std::size_t size = std::min(all - done_, packet.size());
  for (std::size_t n = 0; n < size; ++n)
    packet[n] = source_.at(done_ + n);
  done_ += size;
  last_ = size < packet.size() || done_ == setup_.length;
  cable_->send(control_in, std::span(packet).first(size));
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::give_small(std::uint8_t first, std::uint8_t second, std::size_t size) noexcept {
  small_ = {std::byte{first}, std::byte{second}};
  give({.bytes = small_, .size = size});
  return true;
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::standard() noexcept {
  namespace type = usb::request_type;
  constexpr unsigned both_ways = 0x7f;
  const unsigned recipient = setup_.request_type & both_ways;
  const bool in = setup_.in(), to_device = recipient == type::to_device,
             configured = stage_ == stage::configured;
  switch (setup_.request) {
  case usb::request::get_status:
    return in && setup_.value == 0 && setup_.length == 2 && get_status();
  case usb::request::clear_feature:
  case usb::request::set_feature:
    return !in && setup_.length == 0 && recipient == type::to_endpoint &&
           setup_.value == usb::feature_endpoint_halt &&
           set_halt(setup_.request == usb::request::set_feature);
  case usb::request::set_address:
    // With a configuration it means nothing (9.4.6).
    if (in || !to_device || setup_.value > usb::max_address || setup_.index != 0 ||
        setup_.length != 0 || configured)
      return false;
    cable_->set_address(static_cast<std::uint8_t>(setup_.value));
    stage_ = setup_.value == 0 ? stage::met : stage::addressed;
    finish();
    return true;
  case usb::request::get_descriptor:
    return in && to_device && get_descriptor();
  case usb::request::get_configuration:
    return in && to_device && setup_.value == 0 && setup_.index == 0 && setup_.length == 1 &&
           give_small(configured ? 1 : 0, 0, 1);
  case usb::request::set_configuration:
    return !in && to_device && setup_.index == 0 && setup_.length == 0 && set_configuration();
  case 10: // GET_INTERFACE: there is one setting, 0
    return in && recipient == type::to_interface && configured && has_interface(setup_.index) &&
           setup_.value == 0 && setup_.length == 1 && give_small(0, 0, 1);
  case usb::request::set_interface:
    if (in || recipient != type::to_interface || !configured || !has_interface(setup_.index) ||
        setup_.value != 0 || setup_.length != 0)
      return false;
    begin_anew(setup_.index);
    finish();
    return true;
  default:
    return false;
  }
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::get_descriptor() noexcept {
  const auto which = static_cast<std::uint8_t>(setup_.value & 0xff);
  switch (setup_.value >> 8) {
  case usb::descriptor::device:
    if (which != 0)
      return false;
    give({.bytes = function_->about(), .size = function_->about().size()});
    return true;
  case usb::descriptor::configuration:
    if (which != 0)
      return false;
    give({.bytes = function_->parts(), .size = function_->parts().size()});
    return true;
  case usb::descriptor::string: {
    if (which == 0) {
      static constexpr std::array languages = detail::bytes_of(
          4, usb::descriptor::string, usb::lang_en_us & 0xff, usb::lang_en_us >> 8);
      give({.bytes = languages, .size = languages.size()});
      return true;
    }
    const char* const text = function_->text(which);
    if (text == nullptr)
      return false;
    constexpr std::size_t most = 126; // characters: bLength is a byte
    give({.text = text, .size = 2 + 2 * std::min(__builtin_strlen(text), most)});
    return true;
  }
  default: // DEVICE_QUALIFIER too: one that has no high speed refuses it (9.6.2)
    return false;
  }
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::get_status() noexcept {
  switch (setup_.request_type & 0x1f) {
  case usb::request_type::to_device: // it has the cable's power, and wakes no host
    return setup_.index == 0 && give_small(0, 0, 2);
  case usb::request_type::to_interface:
    return stage_ == stage::configured && has_interface(setup_.index) && give_small(0, 0, 2);
  case usb::request_type::to_endpoint:
    if ((setup_.index & 0xff7f) == 0) // the control endpoint, which is never halted
      return give_small(0, 0, 2);
    return has_endpoint(setup_.index) &&
           give_small((halted_ & bit_of(setup_.index)) != 0 ? 1 : 0, 0, 2);
  default:
    return false;
  }
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::set_halt(bool on) noexcept {
  if ((setup_.index & 0xff7f) != 0) {
    if (!has_endpoint(setup_.index))
      return false;
    const auto endpoint = static_cast<std::uint8_t>(setup_.index);
    if (on) {
      cable_->stall(endpoint);
      halted_ |= bit_of(endpoint);
    } else {
      cable_->unstall(endpoint);
      halted_ &= ~bit_of(endpoint);
    }
  }
  finish();
  return true;
}

// The setting that an interface has is chosen again: its endpoints have no halt and begin with
// DATA0 (9.1.1.5). What was to be sent there goes on.
template <class C, class F>
  requires device_controller<C> && device_function<F, C>
void device<C, F>::begin_anew(std::uint16_t interface_number) noexcept {
  usb::descriptor_walker walk(function_->parts());
  bool inside = false;
  while (const auto view = walk.next())
    if (view->type == usb::descriptor::interface) {
      inside = std::to_integer<std::uint16_t>(view->bytes[2]) == interface_number;
    } else if (inside && view->type == usb::descriptor::endpoint) {
      const auto endpoint = std::to_integer<std::uint8_t>(view->bytes[2]);
      cable_->unstall(endpoint);
      halted_ &= ~bit_of(endpoint);
    }
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::set_configuration() noexcept {
  if (setup_.value > 1 || (stage_ != stage::addressed && stage_ != stage::configured))
    return false;
  // Also the same one again: its endpoints begin anew (9.1.1.5).
  if (stage_ == stage::configured) {
    cable_->close();
    leave_configuration();
    stage_ = stage::addressed;
  }
  // The endpoints first: the host may use them as soon as it has the empty packet.
  if (setup_.value == 1) {
    stage_ = stage::configured;
    function_->open(*cable_);
  }
  finish();
  return true;
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::has_interface(std::uint16_t number) const noexcept {
  return number < std::to_integer<unsigned>(function_->parts()[4]); // bNumInterfaces
}

template <class C, class F>
  requires device_controller<C> && device_function<F, C>
bool device<C, F>::has_endpoint(std::uint16_t address) const noexcept {
  if (stage_ != stage::configured)
    return false;
  usb::descriptor_walker walk(function_->parts());
  while (const auto view = walk.next())
    if (view->type == usb::descriptor::endpoint &&
        std::to_integer<std::uint16_t>(view->bytes[2]) == address)
      return true;
  return false;
}

} // namespace vtr::usb_device
