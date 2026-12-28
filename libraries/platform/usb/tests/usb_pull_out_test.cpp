// A network adapter that is pulled out at any moment of its work, over many seeds: every
// transfer ends, no buffer is lost, each frame is accounted for, and plugged in again it works.
// Mutations: pull_out_mutations.json.
#include "sim_bench.hpp"

#include <vtr/coro/when_all.hpp>
#include <vtr/sim/search.hpp>

using namespace usb_tests;

namespace {

// The adapter while it is used, and what the program saw of it.
struct used {
  ecm_fixture adapter;
  bool out = false;         // pulled out
  std::size_t taken = 0;    // frames that it took to send
  std::size_t canceled = 0; // of those, on the bus when the program detached the driver
  int reads = 0;            // frames read
  std::size_t left = 0;     // transfers that ran when detach() returned
  io::result<void> detached = std::unexpected(io::error::closed);
};

// Sends for as long as the adapter takes frames. Each is one packet.
task<void> send_until_gone(used& a) {
  for (int i = 0; i < 60; ++i) {
    try {
      if (a.adapter.send(60, 1))
        ++a.taken;
    } catch (const io_failure&) {
      co_return;
    }
    co_await a.adapter.b.ex.sleep_for(time::microseconds(50));
  }
}
task<void> read_until_gone(used& a) {
  for (;;) {
    io::completion<std::size_t> got{std::size_t{0}, {}};
    io::testing::caught failure;
    co_await io::testing::receive_caught(a.adapter.e, a.adapter.b.pool.try_acquire(), &got,
                                         &failure);
    if (failure.kind != io::testing::thrown::none || !got.status)
      co_return;
    ++a.reads;
  }
}
// The program detaches the driver at `ends`, with the adapter still in, or some time after it
// was pulled out.
task<void> detach_at(used& a, time::instant ends) {
  co_await a.adapter.b.ex.sleep_until(ends);
  if (!a.out)
    a.canceled = a.adapter.e.tx_in_flight();
  a.detached = co_await a.adapter.e.detach({});
  a.left = a.adapter.e.in_flight();
  while (!a.out)
    co_await a.adapter.b.ex.sleep_for(time::microseconds(100));
}
task<void> work(used& a, time::instant ends) {
  co_await when_all(send_until_gone(a), read_until_gone(a), detach_at(a, ends));
}

void pulled_out(sim::trial& trial) {
  used now;
  ecm_fixture& adapter = now.adapter;
  bench& bus = adapter.b;
  trial.watch(bus.world); // for the times of the notes
  trial.must(adapter.ok, "the adapter starts");
  const auto soon = [&] { return trial.between(time::microseconds(1), time::milliseconds(4)); };
  // From then on it takes nothing more, so what is sent waits on the bus.
  bus.world.after(soon(), [&] {
    if (now.out)
      return;
    trial.note("the adapter is busy, after {} frames", now.taken);
    bus.fn.nak_bulk_out = true;
  });
  bus.world.after(soon(), [&] {
    trial.note("it is pulled out: {} sent, {} of them on the bus, {} read", now.taken,
               adapter.e.tx_in_flight(), now.reads);
    now.out = true;
    bus.hc.detach();
  });
  for (int i = 1; i < 8; ++i)
    bus.world.after(time::microseconds(300) * i,
                    [&] { bus.fn.to_host.push_back(adapter.frame(200, 7)); });

  trial.must(bus.run(work(now, bus.ex.now() + soon())), "sending and reading end");
  trial.must(now.detached.has_value(), "detach() ends what runs");
  trial.must(now.left == 0, "and not before all has ended: {} left", now.left);
  trial.must(bus.pool.available() == bus.pool.count(), "every buffer comes back: {} of {}",
             bus.pool.available(), bus.pool.count());
  const std::size_t arrived = bus.fn.from_host.size();
  trial.must(arrived + adapter.e.stats().tx_errors + now.canceled == now.taken,
             "each frame arrives, is counted as an error, or was canceled: {}, {} and {} of {}",
             arrived, adapter.e.stats().tx_errors, now.canceled, now.taken);

  trial.note("it is plugged in again");
  bus.fn.nak_bulk_out = false;
  bus.fn.to_host.clear();
  bus.hc.attach(&bus.fn);
  io::result<void> again = std::unexpected(io::error::closed);
  trial.must(bus.run(bring_up(bus, adapter.d, adapter.e, again)) && again.has_value(),
             "it starts again");
  trial.must(adapter.send(60, 1), "it takes a frame again");
  adapter.settle();
  trial.must(bus.fn.from_host.size() == arrived + 1, "and the frame arrives");
  bus.fn.to_host.push_back(adapter.frame(200, 9));
  const auto got = adapter.receive_now().status;
  trial.must(got && *got == 200, "and it reads one");
}

} // namespace

TEST_CASE("usb: an adapter pulled out at any moment loses no buffer, and works again") {
  CHECK(sim::search(500, pulled_out));
}
