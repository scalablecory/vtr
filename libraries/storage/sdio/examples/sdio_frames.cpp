// Receives frames from a radio chip, for as long as the program runs: through a bad line, a
// chip that is pulled out, and one that is put back.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

namespace sdio = vtr::sdio;
namespace simulated = vtr::sdio::testing;
using bus_type = sdio::bus<simulated::sim_io_host>; // on a board: hal/sdhci's controller

// The chip, as its data sheet would say: frames come out of one address, each after two
// bytes with its length, the low one first. A length of 0: there is no other. A write to
// another address ends the interrupt.
constexpr std::uint8_t radio_number = 2;
constexpr std::uint32_t frames_at = simulated::fifo_address;
constexpr std::uint32_t interrupt_at = simulated::cause_address;

// guide: read
// Reads the frames that the chip has now. `stop` ends it between two frames, never within one.
template <class Take>
vtr::task<void> read_frames(bus_type::function_type& radio, std::span<std::byte> memory, Take& take,
                            vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    std::array<std::byte, 2> head;
    (void)co_await radio.read(frames_at, sdio::addressing::fixed, 2, vtr::lease::borrow(head));
    const auto length =
        std::to_integer<std::uint32_t>(head[0]) | std::to_integer<std::uint32_t>(head[1]) << 8;
    if (length == 0)
      co_return;
    if (length > memory.size()) // the chip and we are out of step
      throw std::runtime_error("a frame that cannot be");
    const auto frame =
        co_await radio.read(frames_at, sdio::addressing::fixed, length, vtr::lease::borrow(memory));
    take(frame.buffer.bytes());
  }
}
// guide: end

// guide: receive
// Starts the card and receives until something fails, which it throws, or `stop`.
template <class Take>
vtr::task<void> receive_once(vtr::exec::executor& loop, bus_type& bus, Take& take,
                             vtr::io::cancel_token stop) {
  if (!co_await bus.start(stop))
    co_return; // stopped
  auto radio = bus.function(radio_number);
  if (!co_await radio.enable({.block_size = 512}, stop))
    co_return;
  std::puts("the radio is on");
  std::vector<std::byte> memory(2048);
  while (!stop.requested()) {
    // At most a second: a card that is gone raises no interrupt, but a read finds it out.
    vtr::io::linked_cancel_source wait(stop);
    const vtr::exec::executor::deadline until(loop, wait.source(),
                                              loop.now() + vtr::time::seconds(1));
    const auto pending = co_await bus.wait_interrupt(1u << radio_number, wait.token());
    if (pending) // end it first: a frame that comes from here on raises it again
      (void)co_await radio.write_byte(interrupt_at, 1);
    co_await read_frames(radio, memory, take, stop);
  }
}

// The same until `stop`: after a failure it starts the card anew. A chip that keeps half a frame
// through that needs a command of its own in receive_once() to drop it.
template <class Take>
vtr::task<void> receive(vtr::exec::executor& loop, bus_type& bus, Take take,
                        vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      co_await receive_once(loop, bus, take, stop);
    } catch (const vtr::invalid_argument& e) { // another kind of card: a new start changes nothing
      std::printf("not our radio: %s\n", e.what());
      co_return;
    } catch (const std::exception& e) {
      std::printf("the radio is off: %s\n", e.what());
    }
    (void)co_await loop.sleep_until(loop.now() + vtr::time::seconds(1), stop);
  }
}
// guide: end

// guide: send
// Sends a frame, with its length before it as the chip does.
vtr::task<void> send_frame(bus_type::function_type& radio, std::span<const std::byte> frame) {
  std::vector<std::byte> memory{static_cast<std::byte>(frame.size() & 0xff),
                                static_cast<std::byte>(frame.size() >> 8)};
  memory.insert(memory.end(), frame.begin(), frame.end());
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size())); // so many are filled
  (void)co_await radio.write(frames_at, sdio::addressing::fixed, std::move(bytes));
}
// guide: end

// --- the bench: somebody sends, and somebody pulls the card ---

struct bench {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  simulated::sim_io_card card;
  simulated::sim_io_host socket{card};
  bus_type bus{loop, socket};

  void send(std::size_t bytes) {
    auto& radio = card.functions[radio_number];
    radio.fifo_out.push_back(static_cast<std::uint8_t>(bytes & 0xff));
    radio.fifo_out.push_back(static_cast<std::uint8_t>(bytes >> 8));
    radio.fifo_out.insert(radio.fifo_out.end(), bytes, 7);
    radio.cause = true;
  }
  auto seconds(int count) { return loop.sleep_until(loop.now() + vtr::time::seconds(count)); }
};

vtr::task<void> events(bench& on) {
  vtr::exec::task_scope running(on.loop);
  running.spawn(receive(
      on.loop, on.bus,
      [](std::span<const std::byte> frame) { std::printf("a frame of %zu bytes\n", frame.size()); },
      running.token()));
  (void)co_await on.seconds(3);
  on.send(60);
  on.send(1514);
  (void)co_await on.seconds(3);

  auto radio = on.bus.function(radio_number); // that of this start
  const std::vector<std::byte> frame(80);
  co_await send_frame(radio, frame);
  std::printf("sent; the chip got %zu bytes\n", on.card.functions[radio_number].fifo_in.size());

  std::puts("-- an answer is lost on the way");
  on.card.on_wire(simulated::wire::answer_dropped, sdio::cmd::io_rw_extended);
  on.send(100);
  (void)co_await on.seconds(3);

  std::puts("-- the card is pulled out, and put back");
  on.card.removed = true;
  (void)co_await on.seconds(4);
  on.card.removed = false;
  on.card.power_cycle();
  (void)co_await on.seconds(3);
  on.send(200);
  (void)co_await on.seconds(3);

  running.cancel();
  co_await running.join();
  const sdio::bus_stats& seen = on.bus.stats();
  std::printf("%llu answers did not come, %llu cards were lost\n",
              static_cast<unsigned long long>(seen.unanswered),
              static_cast<unsigned long long>(seen.lost_cards));
}

int main() {
  bench on;
  vtr::exec::run(on.loop, events(on), on.world, on.socket);
}
