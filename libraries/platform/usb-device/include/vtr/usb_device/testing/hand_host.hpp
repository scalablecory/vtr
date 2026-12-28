// A host that a test moves by hand, over a wire (wire.hpp), and that judges the device: each
// packet's toggle, its length, what may follow what (USB 2.0, chapters 8 and 9). It does what a
// computer does with a device that it does not know, one transaction at a time, asks again when a
// packet is lost, and gives up where a computer would. Hosted tests only.
//
//   hand_host host(cable, [&] { device.poll(); });
//   host.meet();                                    // reset, address, descriptors, configuration
//   host.in(2);                                     // one IN transaction
//   CHECK(host.faults.empty());
//
// The device's program runs in `work`, called after each step of the wire. It may let time pass
// itself (wire::pass()), as a simulated processor does.
//
// What breaks the protocol goes to `faults`, as text. An answer that is allowed and unwelcome (a
// STALL, a device that is not ready in time) is what the call returns.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::usb_device::testing {

// How a control transfer ended.
enum class ending : std::uint8_t {
  done,
  refused, // a STALL
  late,    // nothing but NAK until the host gave up
  silent,  // no answer, three times
};
// A control transfer's end, and what came in it.
struct control_result {
  ending end = ending::silent;
  std::vector<std::byte> data{}; // that the device gave
};

// The host (above). The wire outlives it.
class hand_host {
public:
  hand_host(wire& cable, std::function<void()> work) : cable_(&cable), work_(std::move(work)) {}

  std::vector<std::string> faults{};
  // Packets that came twice because the device did not hear the ACK. The host dropped them.
  unsigned repeated = 0;
  // Transactions so far. The one with number `spoil_at` has the mishap `spoil_with`.
  std::uint64_t transactions = 0, spoil_at = ~std::uint64_t{};
  mishap spoil_with = mishap::none;
  // Ticks between two calls of `work`, while a packet is on the wire and else.
  std::uint64_t busy_step = ticks_per_us, idle_step = 20 * ticks_per_us;
  // How long it waits for a part of a control transfer.
  std::uint64_t patience = 50 * ticks_per_ms;
  std::uint8_t address = 0;

  // Time passes, and the device's program works.
  void idle(std::uint64_t ticks) {
    const std::uint64_t end = cable_->now() + ticks;
    while (cable_->now() < end)
      step(std::min(idle_step, end - cable_->now()));
  }
  // A bus reset of 10 ms and as long to recover (7.1.7.5). The address is 0 after it.
  void reset() {
    cable_->reset(true);
    idle(10 * ticks_per_ms);
    cable_->reset(false);
    cable_->frames(true);
    idle(10 * ticks_per_ms);
    address = 0;
    in1_ = out1_ = lost_ack_ = 0;
  }

  outcome run(token what, std::uint8_t endpoint, const payload& data = {}) {
    transaction next{.what = what, .address = address, .endpoint = endpoint, .data = data};
    if (transactions++ == spoil_at)
      next.spoiled = spoil_with;
    while (cable_->busy()) // of a cable that was moved meanwhile
      step(busy_step);
    cable_->begin(next);
    while (cable_->busy())
      step(busy_step);
    if (next.spoiled != mishap::none && what == token::in && cable_->last().what == answer::data)
      lost_ack_ |= bit(endpoint);
    return cable_->last();
  }

  // One IN transaction. A repeated packet is dropped and is `none`.
  outcome in(std::uint8_t endpoint, std::size_t longest = packet_room) {
    const bool may_repeat = (lost_ack_ & bit(endpoint)) != 0, spoiled = transactions == spoil_at;
    outcome got = run(token::in, endpoint);
    if (got.what == answer::ack)
      blame("an ACK to an IN token");
    if (got.what != answer::data)
      return got;
    if (got.data.size > longest)
      blame("a packet that is too long");
    if (!spoiled) // the device hears this ACK
      lost_ack_ &= static_cast<std::uint16_t>(~bit(endpoint));
    if (got.data.data1 != ((in1_ & bit(endpoint)) != 0)) {
      if (may_repeat)
        ++repeated;
      else
        blame("the wrong data toggle on endpoint " + std::to_string(endpoint));
      return {};
    }
    in1_ ^= bit(endpoint);
    return got;
  }
  // One OUT transaction with the next toggle; it moves on when the device has said ACK.
  answer out(std::uint8_t endpoint, std::span<const std::byte> bytes) {
    payload data{.data1 = (out1_ & bit(endpoint)) != 0};
    data.set(bytes);
    const answer said = run(token::out, endpoint, data).what;
    if (said == answer::ack)
      out1_ ^= bit(endpoint);
    return said;
  }
  // After CLEAR_FEATURE(ENDPOINT_HALT) both sides begin with DATA0.
  void forget_toggle(std::uint8_t endpoint_address) {
    ((endpoint_address & 0x80) != 0 ? in1_ : out1_) &=
        static_cast<std::uint16_t>(~bit(endpoint_address & 0x0f));
  }

  // The setup packet alone.
  bool setup(const usb::setup_packet& request) {
    payload data{};
    data.size = 8;
    request.encode(std::span(data.bytes).first<8>());
    for (unsigned tries = 0; tries < 3; ++tries) {
      const answer said = run(token::setup, 0, data).what;
      if (said == answer::ack) {
        in1_ |= 1;
        out1_ |= 1;
        lost_ack_ &= 0xfffe;
        return true;
      }
      if (said != answer::none)
        blame("a setup packet that was not taken"); // 8.4.6.4: ACK or nothing
    }
    return false;
  }
  // A whole control transfer (8.5.3). After SET_INTERFACE the interface's endpoints begin with
  // DATA0 (9.1.1.5).
  control_result control(const usb::setup_packet& request, std::span<const std::byte> give = {}) {
    const control_result result = transfer(request, give);
    if (result.end == ending::done && request.request == usb::request::set_interface &&
        request.request_type == usb::request_type::to_interface)
      forget_toggles_of(request.index);
    return result;
  }
  void forget_toggles_of(unsigned interface_number) {
    usb::descriptor_walker walk(parts);
    bool inside = false;
    while (const auto view = walk.next())
      if (view->type == usb::descriptor::interface)
        inside = std::to_integer<unsigned>(view->bytes[2]) == interface_number;
      else if (inside && view->type == usb::descriptor::endpoint)
        forget_toggle(std::to_integer<std::uint8_t>(view->bytes[2]));
  }

private:
  control_result transfer(const usb::setup_packet& request, std::span<const std::byte> give) {
    control_result result;
    if (!setup(request))
      return result;
    result.end = ending::done;
    if (request.in() && request.length != 0) {
      bool more = true;
      while (more) {
        payload packet;
        result.end = insist(packet, [&] { return in(0); });
        if (result.end != ending::done)
          return result;
        const auto bytes = packet.view();
        result.data.insert(result.data.end(), bytes.begin(), bytes.end());
        if (result.data.size() > request.length)
          blame("more data than were asked for");
        more = bytes.size() == packet_room && result.data.size() < request.length;
      }
      payload nothing;
      result.end = insist(nothing, [&] { return outcome{.what = out(0, {})}; });
      return result;
    }
    while (!give.empty()) {
      const auto part = give.first(std::min(give.size(), packet_room));
      payload nothing;
      result.end = insist(nothing, [&] { return outcome{.what = out(0, part)}; });
      if (result.end != ending::done)
        return result;
      give = give.subspan(part.size());
    }
    payload status;
    out1_ |= 1;
    result.end = insist(status, [&] { return in(0); });
    if (result.end == ending::done && status.size != 0)
      blame("data where the empty packet belongs");
    return result;
  }

public:
  // What a computer does with a new device: true when it is configured. The descriptors are in
  // `about` and `parts`.
  bool meet() {
    if (!cable_->sees_device())
      return false;
    reset();
    const auto first = control(usb::get_descriptor(usb::descriptor::device, 0, 64));
    if (first.end != ending::done || first.data.size() < 8)
      return false;
    reset();
    if (control(usb::set_address(5)).end != ending::done)
      return false;
    address = 5;
    idle(2 * ticks_per_ms); // 9.2.6.3
    about = control(usb::get_descriptor(usb::descriptor::device, 0, 18)).data;
    const auto head = control(usb::get_descriptor(usb::descriptor::configuration, 0, 9)).data;
    if (about.size() != 18 || head.size() != 9)
      return false;
    const auto header = usb::parse_configuration_header(head);
    if (!header)
      return false;
    const std::uint16_t size = header->total_length;
    parts = control(usb::get_descriptor(usb::descriptor::configuration, 0, size)).data;
    return parts.size() == size && choose(header->value);
  }
  bool choose(std::uint8_t configuration) {
    if (control(usb::set_configuration(configuration)).end != ending::done)
      return false;
    in1_ &= 1;
    out1_ &= 1;
    lost_ack_ &= 1;
    return true;
  }
  std::vector<std::byte> about{}, parts{};

  void blame(std::string what) { faults.push_back(std::move(what)); }

private:
  static constexpr std::uint16_t bit(unsigned endpoint) noexcept {
    return static_cast<std::uint16_t>(1u << endpoint);
  }
  void step(std::uint64_t ticks) {
    cable_->pass(ticks);
    work_();
  }
  // Until it is taken, or a STALL, or the host's patience ends.
  ending insist(payload& out, const auto& attempt) {
    const std::uint64_t end = cable_->now() + patience;
    unsigned silent = 0;
    while (cable_->now() < end) {
      const unsigned before = repeated;
      const outcome got = attempt();
      if (got.what == answer::stall)
        return ending::refused;
      if (got.what == answer::ack || got.what == answer::data) {
        out = got.data;
        return ending::done;
      }
      if (got.what == answer::nak)
        silent = 0;
      else if (repeated == before && ++silent == 3)
        return ending::silent;
      idle(10 * ticks_per_us);
    }
    return ending::late;
  }

  wire* cable_;
  std::function<void()> work_;
  // A bit for each endpoint: the next toggle, and whether an ACK of the host's was lost.
  std::uint16_t in1_ = 0, out1_ = 0, lost_ack_ = 0;
};

} // namespace vtr::usb_device::testing
