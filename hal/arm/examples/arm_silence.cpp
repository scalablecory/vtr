// A GPS receiver on a serial port, over a model of the PL011's registers. It sends a line now
// and then, until somebody pulls the plug. The program notices, because it does not wait for
// ever.
#include <cstdio>
#include <string_view>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>

// guide: limit
vtr::task<void> listen(vtr::exec::executor& executor, vtr::io::byte_stream auto& receiver,
                       auto& buffers) {
  while (true) {
    vtr::io::cancel_source silence;
    vtr::exec::executor::deadline limit(executor, silence, executor.now() + vtr::time::seconds(2));
    auto got = co_await receiver.read(buffers.try_acquire(), silence.token());
    if (!got.status) { // canceled, by the limit
      std::puts("nothing for 2 seconds");
      co_return;
    }
    if (*got.status == 0)
      co_return;
    const auto text = got.buffer.bytes();
    std::printf("%.*s", static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
  }
}
// guide: end

// The bench: the port, with a clock and the time that a character takes at 4800 baud.
struct bench {
  vtr::arm::testing::pl011_model registers;
  vtr::time::instant time{};
  std::string_view sent = "$GPGLL,4807.038,N,01131.000,E,122031,A\n$GPGLL,4807.040,N,";

  struct clock {
    const bench* on;
    vtr::time::instant now() const noexcept { return on->time; }
  };
  void step() {
    if (!sent.empty()) {
      registers.receive(static_cast<std::uint8_t>(sent.front()));
      sent.remove_prefix(1);
    }
    time = time + vtr::time::microseconds(2083);
  }
};

// guide: loop
// What a board's idle source and interrupt do: the loop polls the port, and goes on in time
// when nobody has anything to do.
struct bench_events {
  bench& desk;
  vtr::arm::pl011::port<vtr::arm::testing::pl011_model::space::bus_type, bench::clock>& port;
  bool poll() noexcept {
    port.poll();
    return false;
  }
  void wait(vtr::time::instant) noexcept { desk.step(); }
};

int main() {
  bench desk;
  bench::clock clock{&desk};
  vtr::arm::pl011::port port(desk.registers.bus(), clock);
  if (!port.open(48'000'000, 4800))
    return 1;
  auto receiver = port.connect();

  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::fixed_buffer_pool<64, 1> buffers;
  bench_events events{desk, port};
  vtr::exec::run(executor, listen(executor, receiver, buffers), events);
}
// guide: end
