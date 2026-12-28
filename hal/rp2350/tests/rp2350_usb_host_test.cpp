// This project's own USB host (vtr/usb/enumerate.hpp) meets this project's device: the RP2350's
// controller, on a model of its registers. The host's packets go over the simulated wire, moved
// and judged by hand_host.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp2350/testing/usb_device_model.hpp>
#include <vtr/rp2350/usb_device.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/device.hpp>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace {

namespace usb = vtr::usb;
using vtr::task;
using vtr::rp2350::testing::usb_device_model;
using vtr::time::seconds;
using vtr::usb::testing::reply;
using namespace vtr::usb_device::testing;

using driver =
    vtr::rp2350::usb_controller<usb_device_model::register_bus, usb_device_model::memory_bus>;
using serial = vtr::usb_device::serial<256>;

// A board at the end of a cable, as the simulated host controller sees a device.
class board_on_a_cable : public usb::testing::function {
public:
  board_on_a_cable() {
    model_.on(cable_);
    model_.hold_in_reset(false);
    usb_block_.start();
    device_.connect();
  }
  reply control(const usb::setup_packet& what, std::span<const std::byte> out,
                usb::testing::bytes& in) override {
    const bool chooses = what.request_type == usb::request_type::to_device &&
                         what.request == usb::request::set_configuration;
    const auto [end, data] = host_.control(what, out);
    in.insert(in.end(), data.begin(), data.end());
    if (end == ending::done && what.request_type == usb::request_type::to_device &&
        what.request == usb::request::set_address) {
      next_ = static_cast<std::uint8_t>(what.value);
      host_.address = next_;
    }
    if (end == ending::done && chooses)
      for (const auto endpoint : {std::uint8_t{0x81}, std::uint8_t{0x82}, std::uint8_t{0x02}})
        host_.forget_toggle(endpoint);
    return end == ending::done ? reply::ack : end == ending::refused ? reply::stall : reply::error;
  }
  void after_status() override { address = next_; }
  // It waits for a while itself, since the host controller's own time stands still meanwhile.
  reply in(std::uint8_t endpoint, std::size_t max, usb::testing::bytes& data) override {
    for (unsigned n = 0; n < 200; ++n) {
      const outcome got = host_.in(endpoint, max);
      if (got.what == answer::data) {
        data.assign(got.data.view().begin(), got.data.view().end());
        return reply::ack;
      }
      if (got.what != answer::nak && got.what != answer::none)
        return got.what == answer::stall ? reply::stall : reply::error;
      host_.idle(ticks_per_ms);
    }
    return reply::nak;
  }
  reply out(std::uint8_t endpoint, std::span<const std::byte> packet) override {
    const answer said = host_.out(endpoint, packet);
    return said == answer::ack ? reply::ack : said == answer::nak ? reply::nak : reply::error;
  }
  void bus_reset() override {
    host_.reset();
    address = next_ = 0;
  }
  void say(const char* text) { text_.add(text); }
  // What the host's side and the controller's model complain of.
  [[nodiscard]] std::string wrong() const {
    std::string all;
    for (const std::string& one : host_.faults)
      all += one + "; ";
    for (const std::string& one : model_.complaints)
      all += one + "; ";
    return all;
  }

private:
  usb_device_model model_{};
  wire cable_{model_};
  driver usb_block_{model_.registers(), model_.memory()};
  wire_clock clock_{cable_};
  serial text_{{.vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "a test"}, clock_};
  vtr::usb_device::device<driver, serial> device_{usb_block_, text_};
  hand_host host_{cable_, [this] { device_.poll(); }};
  std::uint8_t next_ = 0;
};

// What the host learned, and read.
struct met {
  std::string failed = "nothing was tried";
  std::uint16_t vendor = 0, product = 0;
  unsigned interfaces = 0;
  std::string name{}, text{};
};

struct bench : vtr::sim::test_bench {
  usb::testing::sim_host controller;
  board_on_a_cable board;
  usb::device found;
  vtr::fixed_buffer_pool<2048, 4> pool;
  bench() { controller.attach(&board); }
  ~bench() override { controller.shutdown(); }
};

task<void> meet_and_read(bench& b, met& out) {
  const auto speed = co_await usb::reset_root_port(b.controller, b.loop, {});
  if (!speed) {
    out.failed = "no port";
    co_return;
  }
  vtr::lease buffer = b.pool.try_acquire();
  if (!co_await usb::enumerate(b.controller, b.loop, *speed, 7, buffer, b.found, {})) {
    out.failed = "enumerate";
    co_return;
  }
  out.vendor = b.found.descriptor.vendor;
  out.product = b.found.descriptor.product;
  if (!co_await usb::read_string(b.controller, b.loop, b.found, 2, 0x0409, buffer, {})) {
    out.failed = "its name";
    co_return;
  }
  for (std::size_t at = 2; at + 1 < buffer.size(); at += 2)
    out.name.push_back(static_cast<char>(buffer.bytes()[at]));
  const auto configuration =
      co_await usb::read_configuration(b.controller, b.loop, b.found, 0, buffer, {});
  if (!configuration) {
    out.failed = "its configuration";
    co_return;
  }
  std::optional<usb::pipe> text;
  usb::descriptor_walker walk(buffer.bytes());
  while (const auto view = walk.next()) {
    out.interfaces += usb::parse_interface(*view).has_value() ? 1 : 0;
    if (const auto endpoint = usb::parse_endpoint(*view);
        endpoint && endpoint->type == usb::transfer_type::bulk &&
        endpoint->dir() == usb::direction::in)
      text = usb::endpoint_pipe(b.found.address, *endpoint, *speed);
  }
  if (!text) {
    out.failed = "no endpoint for text";
    co_return;
  }
  // The configuration, and DTR.
  for (const usb::setup_packet what :
       {usb::set_configuration(configuration->value),
        usb::setup_packet{
            .request_type = 0x21, .request = 0x22, .value = 3, .index = 0, .length = 0}}) {
    buffer.clear();
    auto done =
        co_await usb::control(b.controller, b.loop, b.found.ep0, what, std::move(buffer), {});
    buffer = std::move(done.buffer);
    if (!done.status) {
      out.failed = "a request without data";
      co_return;
    }
  }
  while (!out.text.ends_with("lamp\r\n")) {
    buffer.clear();
    auto done = co_await usb::submit(b.controller, *text, std::move(buffer), {});
    buffer = std::move(done.buffer);
    if (!done.status) {
      out.failed = "reading";
      co_return;
    }
    for (const std::byte one : buffer.bytes())
      out.text.push_back(static_cast<char>(one));
  }
  out.failed.clear();
}

} // namespace

TEST_CASE("rp2350 usb: this project's own host meets the device and reads its text") {
  bench b;
  met seen;
  b.board.say("ready\nthe second line is longer than a packet, which holds 64 characters\nlamp\n");
  CHECK(b.try_run(meet_and_read(b, seen), seconds(10), b.controller) == bench::end::done);
  CHECK_EQ(seen.failed, "");
  CHECK_EQ(seen.vendor, 0x1209);
  CHECK_EQ(seen.product, 0x0001);
  CHECK_EQ(seen.interfaces, 2u);
  CHECK_EQ(seen.name, "a test");
  CHECK_EQ(seen.text, "ready\r\nthe second line is longer than a packet, which holds 64 "
                      "characters\r\nlamp\r\n");
  CHECK_EQ(b.board.wrong(), "");
}
