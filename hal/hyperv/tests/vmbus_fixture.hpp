// A guest on the simulated host of vmbus_host.hpp: SynIC, bus and channel interrupts on one
// core's loop, in virtual time. Its operations run the loop until they end and return how, as
// text: "ok", "canceled", or what the failure says.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/testing/testing.hpp>

namespace model {

using namespace vtr::hyperv::testing;
using vtr::hyperv::channel_message_type;
using vtr::hyperv::guid;
using vtr::hyperv::testing::access; // not POSIX's
namespace hv = vtr::hyperv;

inline constexpr hv::features every_feature{~std::uint64_t{0}, true};
inline constexpr guid echo_class = hv::parse_guid("00000001-0002-0003-0405-060708090a0b");
inline constexpr guid other_class = hv::parse_guid("10000001-0002-0003-0405-060708090a0b");

inline std::string said(hv::error code) { return hv::describe(code); }

template <std::size_t Offers = 4, std::size_t Gpadls = 4>
struct bus_fixture {
  hypervisor hyper;
  virtual_loop loop;
  vmbus_host host{hyper, loop};
  guest_memory memory{host};
  std::unique_ptr<std::array<hv::page, 2>> pages = std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<access> synic{every_feature, (*pages)[0], (*pages)[1], access{&hyper}};
  vtr::exec::executor ex{vtr::time::clock_ref(loop)};
  std::array<hv::offer_slot, Offers> offers;
  std::array<hv::gpadl_slot, Gpadls> gpadls;
  std::optional<hv::vmbus> bus;
  hv::vmbus_interrupts interrupts{synic};
  // Of the last operation that returns one.
  std::optional<hv::vmbus_version> version;
  vtr::lease returned;
  std::uint32_t shared = 0;

  bus_fixture() {
    synic.enable_source(hv::vmbus_source, 0x40);
    bus.emplace(ex, host, synic, offers, gpadls);
  }
  // However a test ends, the guest broke no rule the host knows.
  ~bus_fixture() {
    returned.reset();
    bus.reset();
    for (const std::string& each : host.violations)
      CHECK_EQ(each, std::string("no violation"));
  }

  void run(vtr::task<void> t) { vtr::exec::run(ex, std::move(t), loop, *bus, interrupts); }
  // Lets virtual time pass, with everything going on.
  void pass(vtr::time::duration span) { run(sleep(ex, span)); }

  std::string connect(hv::vmbus_config config = {.vp = 3}, vtr::io::cancel_token token = {}) {
    std::string how;
    run(connecting(*this, config, token, how));
    return how;
  }
  std::string disconnect(vtr::io::cancel_token token = {}) {
    std::string how;
    run(disconnecting(*this, token, how));
    return how;
  }
  // Opens a channel on `offer` and attaches it. The guest writes the first `out_pages`.
  std::string open(hv::vmbus_channel& channel, const hv::channel_offer& offer,
                   std::size_t ring_pages = 8, std::size_t out_pages = 4,
                   vtr::io::cancel_token token = {}) {
    return open_on(channel, offer, memory.take(ring_pages), out_pages, token);
  }
  // The same in the test's own memory.
  std::string open_on(hv::vmbus_channel& channel, const hv::channel_offer& offer, vtr::lease rings,
                      std::size_t out_pages = 4, vtr::io::cancel_token token = {}) {
    std::string how;
    run(opening(*this, channel, offer, std::move(rings),
                {.vp = 3, .out_ring_bytes = out_pages * 4096}, token, how));
    return how;
  }
  std::string close(hv::vmbus_channel& channel, vtr::io::cancel_token token = {}) {
    std::string how;
    run(closing(*this, channel, token, how));
    return how;
  }
  std::string share(const hv::channel_offer& offer, vtr::lease part,
                    vtr::io::cancel_token token = {}) {
    std::string how;
    run(sharing(*this, offer, std::move(part), token, how));
    return how;
  }
  std::string unshare(std::uint32_t id, vtr::io::cancel_token token = {}) {
    std::string how;
    run(unsharing(*this, id, token, how));
    return how;
  }
  // Connects and returns the echo device's offer.
  hv::channel_offer offered(const guid& type = echo_class) {
    if (!bus->connected())
      CHECK_EQ(connect(), std::string("ok"));
    const auto found = bus->find_offer(type);
    CHECK(found.has_value());
    return found.value_or(hv::channel_offer{});
  }

private:
  static vtr::task<void> sleep(vtr::exec::executor& ex, vtr::time::duration span) {
    (void)co_await ex.sleep_for(span);
  }
  static vtr::task<void> connecting(bus_fixture& self, hv::vmbus_config config,
                                    vtr::io::cancel_token token, std::string& out) {
    try {
      self.version = co_await self.bus->connect(config, token);
      out = self.version ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> disconnecting(bus_fixture& self, vtr::io::cancel_token token,
                                       std::string& out) {
    try {
      const bool done = co_await self.bus->disconnect(token);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> opening(bus_fixture& self, hv::vmbus_channel& channel,
                                 hv::channel_offer offer, vtr::lease rings,
                                 hv::open_options options, vtr::io::cancel_token token,
                                 std::string& out) {
    try {
      const bool done = co_await self.bus->open(channel, offer, std::move(rings), options, token);
      out = done ? "ok" : "canceled";
      if (done)
        self.interrupts.attach(channel);
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> closing(bus_fixture& self, hv::vmbus_channel& channel,
                                 vtr::io::cancel_token token, std::string& out) {
    self.interrupts.detach(channel);
    try {
      self.returned = co_await self.bus->close(channel, token);
      out = self.returned ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> sharing(bus_fixture& self, hv::channel_offer offer, vtr::lease part,
                                 vtr::io::cancel_token token, std::string& out) {
    try {
      const auto id = co_await self.bus->share(offer, std::move(part), token);
      out = id ? "ok" : "canceled";
      self.shared = id.value_or(0);
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> unsharing(bus_fixture& self, std::uint32_t id, vtr::io::cancel_token token,
                                   std::string& out) {
    try {
      self.returned = co_await self.bus->unshare(id, token);
      out = self.returned ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
};

// A device that sends every packet back: as a completion if one was asked for. While the guest
// has no room for one, it reads no more.
inline host_device echo_device(std::uint8_t instance = 1) {
  host_device device;
  device.type = echo_class;
  device.instance.bytes[0] = instance;
  const auto held = std::make_shared<std::optional<host_packet>>();
  const auto answer = [](vmbus_host& host, host_channel& channel, const host_packet& packet) {
    const std::uint16_t type = (packet.flags & 1) != 0 ? 11 : 6;
    return host.send(channel, type, 0, packet.transaction, {}, packet.payload);
  };
  device.on_packet = [held, answer](vmbus_host& host, host_channel& channel,
                                    const host_packet& packet) {
    if (answer(host, channel, packet))
      return;
    *held = packet;
    channel.paused = true;
  };
  device.on_space = [held, answer](vmbus_host& host, host_channel& channel) {
    if (!*held || !answer(host, channel, **held))
      return;
    held->reset();
    host.resume(channel);
  };
  return device;
}

} // namespace model
