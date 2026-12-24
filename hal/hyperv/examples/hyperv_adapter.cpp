// A network adapter that is taken away while the program runs, and another in its place: what a
// user does with two clicks in the settings of a virtual machine. The switch here is simulated.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>

// guide: adapter
namespace hv = vtr::hyperv;

constexpr std::size_t pages(std::size_t bytes) { return (bytes + 4095) / 4096; }

// The memory of an adapter. Make it static, because a host that stops answering keeps it.
struct adapter_memory {
  static constexpr std::size_t ring_bytes = 32 * 4096; // one to the host, and one from it
  static constexpr std::size_t receive_bytes = 128 * 4096;
  static constexpr auto slots = hv::netvsc_slots::most(ring_bytes, receive_bytes);

  std::array<hv::page, pages(2 * ring_bytes)> rings;
  std::array<hv::page, pages(receive_bytes)> receive;
  std::array<hv::page, pages(slots.work_bytes())> work;
  std::array<hv::page, pages(slots.record_bytes())> records;

  hv::netvsc_memory lend() {
    const auto all = [](auto& part) {
      return vtr::lease::borrow(std::as_writable_bytes(std::span(part)));
    };
    return {all(rings), all(receive), all(work), all(records)};
  }
};

// Your program goes here. This one tells of each frame, until `stop` or the adapter's end, which
// throws.
vtr::task<void> use(hv::netvsc& card, vtr::io::cancel_token stop) {
  const auto& mac = card.mac().bytes;
  std::printf("adapter ...:%02x:%02x, link %s\n", static_cast<unsigned>(mac[4]),
              static_cast<unsigned>(mac[5]), card.link_up() ? "up" : "down");
  static std::array<std::byte, 2048> buffer;
  while (!stop.requested()) {
    const auto got = co_await card.receive(vtr::lease::borrow(buffer), stop);
    if (got.status) // or it was longer than the buffer, or we are to stop
      std::printf("a frame of %d bytes\n", static_cast<int>(got.buffer.size()));
  }
}

// Uses the host's network adapter for as long as there is one, and then waits for the next, until
// `stop`. Ends, or throws a vtr::failure, when the host keeps the memory of an adapter that is
// gone. Nobody may use that memory then, until bus.disconnect() has got it back.
vtr::task<void> keep(hv::netvsc& card, hv::vmbus& bus, std::uint32_t vp, adapter_memory& memory,
                     vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto offer =
        co_await bus.wait_offer(hv::network_class, 0, vtr::time::instant::max(), stop);
    if (!offer)
      co_return; // stopped
    try {
      const hv::netvsc_config settings{
          .vp = vp, .out_ring_bytes = memory.ring_bytes, .slots = memory.slots};
      if (co_await card.start(*offer, memory.lend(), settings, stop))
        co_await use(card, stop);
    } catch (const vtr::failure& failed) {
      std::printf("the adapter ended: %s\n", failed.what());
    }
    (void)co_await card.stop();
    (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // one that fails at once, too
    if (bus.withheld_pages() != 0)
      co_return; // the host has not said that it is done with them
  }
}
// guide: end

namespace {

vtr::task<void> program(hv::netvsc& card, hv::vmbus& bus, vtr::exec::executor& loop) {
  static adapter_memory memory;
  try {
    (void)co_await bus.connect({.vp = 0});
    vtr::io::cancel_source stop;
    const vtr::exec::executor::deadline end(loop, stop, loop.now() + vtr::time::seconds(20));
    co_await keep(card, bus, 0, memory, loop, stop.token());
    (void)co_await bus.disconnect();
  } catch (const vtr::failure& failed) {
    std::printf("no network: %s\n", failed.what());
  }
}

} // namespace

int main() {
  namespace sim = hv::testing;
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host(hypervisor, clock);
  sim::netvsp first(host), second(host);
  second.mac[5] = 4;
  host.add(first.device);

  const auto at = [&](int seconds, auto what) { clock.after(vtr::time::seconds(seconds), what); };
  at(1, [&] { first.arrive(sim::frame_bytes(60)); });
  at(2, [&] { host.rescind(first.device); }); // somebody removes the adapter
  at(9, [&] { host.add(second.device); });    // and adds another
  at(10, [&] { second.arrive(sim::frame_bytes(1514)); });

  static hv::page messages, events;
  hv::basic_synic<sim::access> interrupts({.privileges = ~0ull, .direct_timers = true}, messages,
                                          events, {&hypervisor});
  interrupts.enable_source(hv::vmbus_source, 0x40);
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  hv::vmbus_interrupts channels(interrupts);
  std::array<hv::offer_slot, 8> offers;
  std::array<hv::gpadl_slot, 4> shares;
  hv::vmbus bus(loop, host, interrupts, offers, shares);
  hv::netvsc card(loop, bus, channels);
  vtr::exec::run(loop, program(card, bus, loop), clock, bus, channels, card);
}
