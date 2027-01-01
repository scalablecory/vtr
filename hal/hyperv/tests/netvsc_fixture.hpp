// The network driver on the simulated switch port of netvsp_model.hpp, in virtual time; also
// the fixture of the packet_device contract suite.
#pragma once

#include "vmbus_fixture.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace model {

inline std::string said(hv::netvsc_error code) { return hv::describe(code); }

// What a test may choose of the driver's side.
struct netvsc_options {
  std::size_t ring_pages = 8, out_pages = 4, receive_pages = 16;
  std::uint16_t mtu = 1500;
  vtr::time::duration keepalive_idle = vtr::time::seconds(5);
  std::optional<hv::netvsc_slots> slots = {}; // the fixture's, unless one is given
  bool asks = false;                          // the core's loop says that it asks before it sleeps
};
constexpr std::size_t pages_for(std::size_t bytes) { return (bytes + 4095) / 4096; }

template <std::size_t Sends = 60, std::size_t Received = 128, std::size_t Transfers = 65>
struct netvsc_fixture : bus_fixture<> {
  using device_type = hv::netvsc;
  static constexpr std::size_t buffers = 160;

  netvsp port{host};
  static constexpr hv::netvsc_slots slots{Sends, Received, Transfers};
  std::unique_ptr<vtr::fixed_buffer_pool<2048, buffers>> pool =
      std::make_unique<vtr::fixed_buffer_pool<2048, buffers>>();
  std::optional<hv::netvsc> nic;
  hv::netvsc_memory back; // what the last stop() returned

  netvsc_fixture() {
    host.add(port.device);
    nic.emplace(ex, *bus, interrupts);
  }
  // Whatever a test did, a stop gets everything back.
  ~netvsc_fixture() {
    if (nic)
      CHECK_EQ(stop(), std::string("ok"));
    nic.reset();
    back = {};
    CHECK_EQ(pool->available() + lost, buffers);
    if (lost != 0) { // a pool refuses to end with leases out
      static auto* const kept = new std::vector<decltype(pool)>;
      kept->push_back(std::move(pool));
    }
  }
  std::size_t lost = 0; // frames a test expects the device to drop, never released

  // The core's sleep, which asks its channels first. Without netvsc_options::asks it always may.
  struct sleep_type {
    netvsc_fixture* of;
    bool poll() {
      of->hyper.looks();
      return of->loop.poll();
    }
    void wait(vtr::time::instant deadline) {
      if (of->interrupts.before_sleep() && !of->hyper.woken())
        of->loop.wait(deadline);
    }
  };
  void run_all(vtr::task<void> work) {
    sleep_type sleep{this};
    vtr::exec::run(ex, std::move(work), sleep, *bus, interrupts, *nic);
  }
  void pass(vtr::time::duration span) { run_all(sleeping(ex, span)); }

  std::string start(netvsc_options how = {}, vtr::io::cancel_token token = {},
                    vtr::time::duration reply_timeout = vtr::time::seconds(10)) {
    std::string said;
    if (how.asks)
      interrupts.asks_before_sleep();
    run_all(start_task(how, token, reply_timeout, said));
    return said;
  }
  // Starts without waiting for the end, which `out` tells of later.
  void begin_start(std::string& out, vtr::time::duration reply_timeout) {
    vtr::start_detached(start_task({}, {}, reply_timeout, out));
  }
  std::string stop() {
    std::string said;
    run_all(stopping(*nic, back, said));
    return said;
  }
  // Sends a frame of `bytes` whose content depends on `seed`: "sent", "full", or the failure.
  std::string send(std::size_t bytes, std::uint8_t seed = 1) {
    vtr::lease frame = pool->try_acquire();
    fill(frame.append(static_cast<std::uint32_t>(bytes)), seed);
    return send(std::move(frame));
  }
  std::string send(vtr::lease frame) {
    try {
      return nic->try_transmit(std::move(frame)) ? "sent" : "full";
    } catch (const vtr::failure& failure) {
      return failure.what();
    }
  }
  // Receives one frame: its content in `got`, and "ok", the value's name or the failure.
  // Canceled after 30 s: the keepalive's timer would keep a loop going that waits for nothing.
  std::string receive(frame_bytes& got, vtr::io::cancel_token token = {}) {
    std::string said;
    vtr::io::linked_cancel_source either(token);
    const vtr::exec::executor::deadline limit(ex, either.source(),
                                              ex.now() + vtr::time::seconds(30));
    run_all(receiving(*nic, pool->try_acquire(), either.token(), got, said));
    return said;
  }
  static void fill(std::span<std::byte> out, std::uint8_t seed) {
    for (std::size_t i = 0; i < out.size(); ++i)
      out[i] = static_cast<std::byte>(seed + i * 7);
  }
  static frame_bytes frame(std::size_t bytes, std::uint8_t seed = 1) {
    frame_bytes out(bytes);
    fill(out, seed);
    return out;
  }
  static frame_bytes tagged(std::size_t bytes, std::uint16_t tag, std::uint8_t seed = 1) {
    frame_bytes out = frame(bytes, seed);
    out[12] = std::byte{0x81};
    out[13] = std::byte{0};
    out[14] = static_cast<std::byte>(tag >> 8);
    out[15] = static_cast<std::byte>(tag);
    return out;
  }

  // --- the contract suite's --------------------------------------------------------------
  hv::netvsc& device() { return *nic; }
  vtr::task<void> inject(std::span<const std::byte> bytes) {
    port.arrive(frame_bytes(bytes.begin(), bytes.end()));
    co_return;
  }
  vtr::task<std::size_t> capture(std::span<std::byte> out) {
    if (port.sent.empty())
      co_return 0;
    const frame_bytes next = std::move(port.sent.front());
    port.sent.pop_front();
    std::ranges::copy(next, out.begin());
    // Its completion is taken before the pool is counted.
    (void)co_await ex.sleep_for(vtr::time::microseconds(1));
    co_return next.size();
  }
  vtr::lease buffer() { return pool->try_acquire(); }
  std::size_t buffers_free() const { return pool->available(); }
  void fail_device() { host.rescind(port.device); }
  bool run(vtr::task<void> work) {
    run_all(std::move(work));
    return true;
  }

private:
  static vtr::task<void> sleeping(vtr::exec::executor& ex, vtr::time::duration span) {
    (void)co_await ex.sleep_for(span);
  }
  vtr::task<void> start_task(const netvsc_options& how, vtr::io::cancel_token token,
                             vtr::time::duration reply_timeout, std::string& out) {
    const hv::channel_offer offer = offered(hv::network_class);
    const hv::netvsc_slots kept = how.slots.value_or(slots);
    return starting(*nic, offer,
                    {memory.take(how.ring_pages), memory.take(how.receive_pages),
                     memory.take(pages_for(kept.work_bytes())),
                     memory.take(pages_for(kept.record_bytes()))},
                    {.vp = 3,
                     .out_ring_bytes = how.out_pages * 4096,
                     .slots = kept,
                     .mtu = how.mtu,
                     .reply_timeout = reply_timeout,
                     .keepalive_idle = how.keepalive_idle},
                    token, out);
  }
  static vtr::task<void> starting(hv::netvsc& nic, hv::channel_offer offer, hv::netvsc_memory given,
                                  hv::netvsc_config config, vtr::io::cancel_token token,
                                  std::string& out) {
    try {
      const bool done = co_await nic.start(offer, std::move(given), config, token);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> stopping(hv::netvsc& nic, hv::netvsc_memory& out_back, std::string& out) {
    try {
      out_back = co_await nic.stop();
      out = "ok";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> receiving(hv::netvsc& nic, vtr::lease buffer, vtr::io::cancel_token token,
                                   frame_bytes& got, std::string& out) {
    try {
      const auto done = co_await nic.receive(std::move(buffer), token);
      out = done.status ? "ok" : std::string(vtr::to_string(done.status.error()));
      got.assign(done.buffer.bytes().begin(), done.buffer.bytes().end());
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
};

} // namespace model
