// A simulated HID boot keyboard for the class-driver and controller tests (hosted: it
// allocates), written from HID 1.11 and shaped like QEMU's usb-kbd: one interface (class 3,
// subclass boot, protocol keyboard), a HID descriptor, interrupt IN endpoint 1 (8 bytes,
// 10 ms). It sends each queued report once and NAKs with none, as SET_IDLE(0) asks. Switches
// for refused requests, an endpoint that stalls always, and one halted until
// CLEAR_FEATURE(ENDPOINT_HALT). It does not check data toggles: the controller's model does.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <span>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::usb::testing {

// The keyboard as the bus sees it; a test queues its reports with press() or type().
class keyboard_model : public standard_function {
public:
  // A low-speed keyboard's control packets are 8 bytes (USB 2.0 5.5.3).
  explicit keyboard_model(usb::speed device_speed = usb::speed::full) {
    speed = device_speed;
    if (speed == usb::speed::low)
      max_packet0 = 8;
    put(device_descriptor, {18, descriptor::device, 0x00, 0x02, 0, 0, 0, max_packet0, 0x27, 0x06,
                            0x01, 0x00, 0, 1, 0, 0, 0, 1});
    bytes c;
    put(c, {9, descriptor::configuration, 0, 0, 1, 1, 0, 0xa0, 50});
    put(c, {9, descriptor::interface, 0, 0, 1, hid::class_hid, hid::subclass_boot,
            hid::protocol_keyboard, 0});
    put(c, {9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0}); // HID 1.11, one report descriptor
    put(c, {7, descriptor::endpoint, 0x81, 3, 8, 0, 10});
    c[2] = static_cast<std::byte>(c.size());
    configurations = {c};
  }
  std::deque<bytes> reports;
  int protocol = -1, idle = -1;
  bool refuse_idle = false, refuse_protocol = false, stall_reports = false;
  bool halted = false; // STALL until CLEAR_FEATURE(ENDPOINT_HALT) of 0x81 (9.4.5)
  unsigned halts_cleared = 0;
  // The next N reports are gone, and their reads fail. For sim_host alone, which knows no data
  // PIDs: a real device keeps a report until it hears that it was taken, so over dwc2's sim_dwc2 a
  // driver cannot tell of such a loss. There a split transaction is lost (its `tt`).
  unsigned lose_next = 0;

  void press(std::uint8_t modifiers, std::initializer_list<std::uint8_t> keys) {
    bytes r(8, std::byte{0});
    r[0] = std::byte{modifiers};
    std::size_t i = 2;
    for (auto k : keys)
      r[i++] = std::byte{k};
    reports.push_back(r);
  }
  // A key pressed and released.
  void type(std::uint8_t key) {
    press(0, {key});
    press(0, {});
  }
  reply in(std::uint8_t ep, std::size_t max, bytes& data) override {
    data.clear();
    if (configuration != 1 || ep != 1 || stall_reports || halted)
      return reply::stall;
    if (reports.empty())
      return reply::nak;
    data = reports.front();
    if (data.size() > max)
      data.resize(max);
    reports.pop_front();
    if (lose_next != 0) {
      --lose_next;
      return reply::error;
    }
    return reply::ack;
  }
  reply out(std::uint8_t, std::span<const std::byte>) override { return reply::stall; }

protected:
  void on_clear_halt(std::uint8_t ep) override {
    if (ep == 0x81) {
      halted = false;
      ++halts_cleared;
    }
  }
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes&) override {
    if (s.request_type != (request_type::class_ | request_type::to_interface) || s.index != 0)
      return reply::stall;
    if (s.request == hid::request_set_protocol && !refuse_protocol) {
      protocol = s.value;
      return reply::ack;
    }
    if (s.request == hid::request_set_idle && !refuse_idle) {
      idle = s.value >> 8;
      return reply::ack;
    }
    return reply::stall;
  }
};

} // namespace vtr::usb::testing
