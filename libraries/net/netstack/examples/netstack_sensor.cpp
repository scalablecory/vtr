// A sensor board sends a reading a second over UDP to a collector, on a cable that loses one
// frame in five. Each machine is put together as a board's own program does it: a network card,
// its frames, a stack with only the protocols it uses, and a loop that runs them. Here the card
// and the cable are simulated, so the run takes no time.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/system.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace net = vtr::net;
namespace sim = vtr::sim;

namespace {

// guide: machine
// UDP and ARP only: no TCP, no pieces put together again, no multicast groups. What the stack
// does not have, the program does not link.
constexpr net::stack_limits limits{
    .connections = 0, .listeners = 0, .udp_sockets = 2, .reassembly = 0, .groups = 0};
using small_stack = net::protocol_stack<net::protocols_of(limits)>;

// One machine: the frames it sends and receives, its card, and its stack. `secret` keys the
// stack's sequence numbers and ports: from the machine's entropy at start-up.
struct machine {
  machine(sim::ethernet_segment& cable, io::mac_address mac, io::ipv4_address address,
          vtr::time::clock_ref clock, vtr::random::key secret)
      : card(cable, mac),
        stack({.secret = secret, .mac = mac, .ip = {address, 24, {}}}, limits, clock, frames, {}) {
    net::attach_device(stack, card); // what the stack sends goes to the card
  }
  vtr::paged_buffer_pool<> frames{2048}; // one frame each, taken as they are needed
  sim::packet_port card;                 // on a board: its network card's driver
  small_stack stack; // the last member, so it goes first, then the card, then the frames
};
// guide: end

const auto collector_address = io::ipv4_address::from_octets(10, 0, 0, 1);

// guide: work
// The sensor: ten readings, a second apart. UDP sends each once; what the cable loses is lost.
vtr::task<void> report(machine& sensor, exec::executor& loop, io::cancel_source& stop) {
  net::udp_socket out = sensor.stack.udp_bind(0);
  for (int n = 1; n <= 10; ++n) {
    vtr::lease reading = sensor.frames.try_acquire();
    if (reading.empty()) {
      std::printf("reading %d: no memory to send it\n", n);
    } else {
      char text[32];
      const int size = std::snprintf(text, sizeof text, "reading %d: %.1f C", n, 20.0 + n * 0.1);
      reading.append(std::string_view(text, static_cast<std::size_t>(size)));
      const auto sent = co_await out.send_to(std::move(reading), {collector_address, 9000});
      if (!sent.status) {
        const std::string_view why = io::to_string(sent.status.error());
        std::printf("reading %d: not sent, %.*s\n", n, static_cast<int>(why.size()), why.data());
      }
    }
    co_await loop.sleep_for(vtr::time::seconds(1));
  }
  stop.request_cancel();
}

// The collector: prints what arrives, until `stop`.
vtr::task<void> collect(machine& collector, io::cancel_token stop) {
  net::udp_socket in = collector.stack.udp_bind(9000);
  while (true) {
    // Out of memory, the lease is empty: the next datagram is then taken, and lost, at once.
    auto got = co_await in.receive_from(collector.frames.try_acquire(), stop);
    if (!got.status)
      co_return; // stopped: an unconnected socket's only value is canceled
    if (got.status->truncated) {
      std::printf("a reading lost: no memory for it\n");
      continue;
    }
    const auto text = got.buffer.bytes();
    std::printf("heard %.*s\n", static_cast<int>(text.size()),
                reinterpret_cast<const char*>(text.data()));
  }
}

// Both programs, and each machine's receive loop, until the sensor is done.
vtr::task<void> both(machine& sensor, machine& collector, exec::executor& loop) {
  io::cancel_source stop;
  co_await exec::when_all(
      stop, report(sensor, loop, stop), collect(collector, stop.token()),
      net::receive_loop(sensor.stack, sensor.card, sensor.frames, stop.token()),
      net::receive_loop(collector.stack, collector.card, collector.frames, stop.token()));
}
// guide: end

} // namespace

// guide: run
int main() {
  sim::world world(7); // the seed: which frames the cable loses
  sim::io_backend backend(world);
  sim::virtual_clock clock(world);
  sim::ethernet_segment cable(backend, {.loss = 0.2});
  exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source entropy; // the operating system's; a board reads its own
  vtr::random::key sensor_secret{0, 0}, collector_secret{0, 0};
  if (!vtr::random::make_key(entropy, sensor_secret) ||
      !vtr::random::make_key(entropy, collector_secret)) {
    std::printf("no entropy: no stack\n");
    return 1;
  }
  machine sensor(cable, {{2, 0, 0, 0, 0, 2}}, io::ipv4_address::from_octets(10, 0, 0, 2),
                 vtr::time::clock_ref(clock), sensor_secret);
  machine collector(cable, {{2, 0, 0, 0, 0, 1}}, collector_address, vtr::time::clock_ref(clock),
                    collector_secret);
  std::printf("each stack's tables: %zu bytes\n",
              small_stack::table_bytes<small_stack::protocols>(limits));
  exec::run(loop, both(sensor, collector, loop), world, sensor.stack, collector.stack);
}
// guide: end
