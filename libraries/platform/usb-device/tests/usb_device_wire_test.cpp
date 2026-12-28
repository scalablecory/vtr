// The judge judged: the wire's times against USB 2.0's numbers, and the hand-moved host against
// devices that break the protocol, one fault each. A host that is silent about one of them would
// let the same fault pass in a real driver.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

using namespace vtr::usb_device::testing;
namespace usb = vtr::usb;
using vtr::usb_device::event;
using vtr::usb_device::happened;

namespace {

enum class flaw : std::uint8_t {
  none,
  toggle_stands,   // the same toggle again, though the host said ACK
  toggle_from_one, // the first packet of an endpoint is DATA1
  setup_refused,   // a NAK for a setup packet
  acks_in,         // an ACK for an IN token
  full_status,     // data where the empty packet belongs
  too_much,        // more than the host asked for
  deaf,            // no answer
};

// A plain controller with one flaw between it and the wire.
class flawed final : public port {
public:
  explicit flawed(plain_controller& inner) : inner_(inner) {}
  flaw has = flaw::none;

  [[nodiscard]] bool attached() const noexcept override { return inner_.attached(); }
  void bus_reset(bool on) noexcept override { inner_.bus_reset(on); }
  void frame(std::uint16_t number) noexcept override { inner_.frame(number); }
  answer arrived(token what, std::uint8_t address, std::uint8_t endpoint,
                 payload& reply) noexcept override {
    if (has == flaw::deaf)
      return answer::none;
    if (what == token::in && has == flaw::acks_in)
      return answer::ack;
    const answer said = inner_.arrived(what, address, endpoint, reply);
    if (said == answer::data) {
      if (has == flaw::toggle_stands && endpoint != 0)
        reply.data1 = false;
      if (has == flaw::toggle_from_one && endpoint != 0)
        reply.data1 = !reply.data1;
      if (has == flaw::full_status && reply.size == 0)
        reply.size = 1;
      if (has == flaw::too_much && reply.size == 18)
        reply.size = 19;
    }
    return said;
  }
  answer data(const payload& packet) noexcept override {
    if (has == flaw::setup_refused)
      return answer::nak;
    return has == flaw::deaf ? answer::none : inner_.data(packet);
  }
  void answered(bool acknowledged) noexcept override { inner_.answered(acknowledged); }
  void pass(std::uint64_t ticks) noexcept override { inner_.pass(ticks); }

private:
  plain_controller& inner_;
};

// A device that answers every request with 18 bytes or with the empty packet, and always has a
// packet of three bytes on endpoint 2.
struct bench {
  plain_controller chip{};
  flawed between{chip};
  wire cable{between};
  hand_host host{cable, [this] { work(); }};

  bench() {
    chip.connect(true);
    host.reset();
    work();
  }
  void work() {
    static constexpr std::array<std::byte, 18> bytes{};
    for (event e = chip.next_event(); e.what != happened::none; e = chip.next_event()) {
      if (e.what == happened::reset) {
        chip.open(0x82, usb::transfer_type::bulk);
        chip.open(0x02, usb::transfer_type::bulk);
        chip.send(0x82, std::span(bytes).first(3));
      } else if (e.what == happened::sent && e.endpoint == 0x82) {
        chip.send(0x82, std::span(bytes).first(3));
      } else if (e.what == happened::setup) {
        chip.receive(0x00);
        chip.send(0x80, e.setup.in() ? std::span(bytes) : std::span<const std::byte>{});
      }
    }
  }
  // What a host does with a device, in short.
  void everything() {
    (void)host.control(usb::get_descriptor(usb::descriptor::device, 0, 18));
    (void)host.control(usb::set_configuration(1));
    (void)host.in(2);
    (void)host.in(2);
    (void)host.in(2);
  }
  [[nodiscard]] bool blamed(const char* what) const {
    for (const std::string& fault : host.faults)
      if (fault.find(what) != std::string::npos)
        return true;
    return false;
  }
};

TEST_CASE("usb-device wire: a device without a flaw is not blamed") {
  bench b;
  b.everything();
  CHECK(b.host.faults.empty());
  CHECK_EQ(b.host.transactions, 3u + 2u + 3u);
  CHECK_EQ(b.chip.misuses, 0u);
}

TEST_CASE("usb-device wire: the host blames each flaw by its name") {
  struct row {
    flaw what;
    const char* says;
  };
  for (const row r : {row{flaw::toggle_stands, "toggle"}, row{flaw::toggle_from_one, "toggle"},
                      row{flaw::setup_refused, "setup"}, row{flaw::acks_in, "an ACK to an IN"},
                      row{flaw::full_status, "empty packet"}, row{flaw::too_much, "more data"}}) {
    bench b;
    b.between.has = r.what;
    b.everything();
    CHECK_EQ(std::string(b.blamed(r.says) ? "" : r.says), "");
  }
}

TEST_CASE("usb-device wire: a device that does not answer is silent, and one that waits is late") {
  bench b;
  b.between.has = flaw::deaf;
  CHECK(b.host.control(usb::set_configuration(1)).end == ending::silent);
  b.between.has = flaw::none;
  b.chip.stall(0x80);
  // The setup packet clears the stall, and the program answers.
  CHECK(b.host.control(usb::set_configuration(1)).end == ending::done);

  plain_controller idle;
  wire cable(idle);
  hand_host host(cable, [] {});
  idle.connect(true);
  host.reset();
  const std::uint64_t before = cable.now();
  CHECK(host.control(usb::set_configuration(1)).end == ending::late);
  CHECK(cable.now() - before >= 50 * ticks_per_ms);
}

TEST_CASE("usb-device wire: a lost packet costs a repetition, and nothing is lost or doubled") {
  std::string failed;
  for (const mishap how : {mishap::token_lost, mishap::data_damaged, mishap::handshake_lost})
    for (unsigned nth = 0; nth < 8; ++nth) {
      bench b;
      b.host.spoil_at = nth;
      b.host.spoil_with = how;
      const auto got = b.host.control(usb::get_descriptor(usb::descriptor::device, 0, 18));
      const bool set = b.host.control(usb::set_configuration(1)).end == ending::done;
      unsigned packets = 0;
      for (unsigned n = 0; n < 6; ++n)
        packets += b.host.in(2).what == answer::data ? 1 : 0;
      if (got.end != ending::done || got.data.size() != 18 || !set || !b.host.faults.empty() ||
          packets < 5 || b.host.repeated > 1)
        failed += " " + std::to_string(static_cast<int>(how)) + ":" + std::to_string(nth);
    }
  CHECK_EQ(failed, "");
}

// 8.4.4 and 7.1.18: a token is 35 bits with its end, a data packet 35 and its bytes, a handshake
// 19; at 12 Mbit/s and 48 MHz a bit is 4 ticks.
TEST_CASE("usb-device wire: packets take the time of their bits") {
  bench b;
  const auto length = [&](token what, std::size_t size) {
    payload data{};
    data.size = size;
    b.cable.frames(false);
    const std::uint64_t before = b.cable.now();
    b.cable.begin({.what = what, .address = 0, .endpoint = 2, .data = data});
    while (b.cable.busy())
      b.cable.pass(1);
    return b.cable.now() - before;
  };
  CHECK_EQ(length(token::in, 0), 4u * (35 + 4 + 35 + 3 * 8 + 4 + 19));
  b.chip.receive(0x02);
  CHECK_EQ(length(token::out, 64), 4u * (35 + 4 + 35 + 64 * 8 + 4 + 19));
}

TEST_CASE("usb-device wire: nothing passes over a cable that is out") {
  bench b;
  b.cable.plug(false);
  CHECK(!b.cable.sees_device());
  CHECK(b.host.in(2).what == answer::none);
  b.host.idle(4 * ticks_per_ms);
  b.cable.plug(true);
  CHECK(b.cable.sees_device());
  CHECK(b.host.in(2).what == answer::data);
}

} // namespace
