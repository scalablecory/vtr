// serial::port: a line of 16 characters from the UART to a task that waits for it.
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/time/time.hpp>

namespace {

constexpr std::string_view line = "GPS 47.3 8.5 ok\n";
static_assert(line.size() == 16);

struct still_clock {
  vtr::time::instant at{};
  [[nodiscard]] vtr::time::instant now() const noexcept { return at; }
};

// A UART that has one more line whenever it is asked for it.
struct endless {
  const std::size_t* lines;
  std::size_t at = 0;
  std::uint32_t baud() const noexcept { return 115'200; }
  void listen(bool) noexcept {}
  std::optional<vtr::serial::character> take() noexcept {
    if (at == *lines * line.size())
      return std::nullopt;
    return vtr::serial::character{line[at++ % line.size()]};
  }
};

vtr::task<void> read(auto& port, vtr::io::cancel_token stop, std::uint64_t& sum) {
  std::array<char, 32> room;
  while (const auto got = co_await port.read_line(room, stop))
    sum += got->size();
}

} // namespace

BENCHMARK("serial_port: a line of 16 characters to a task that waits", n) {
  still_clock clock;
  std::size_t lines = 0;
  vtr::serial::port<endless> port(clock, &lines);
  port.start();
  clock.at += vtr::serial::line_pause(115'200);
  (void)port.poll();
  vtr::io::cancel_source stop;
  std::uint64_t sum = 0;
  vtr::start_detached(read(port, stop.token(), sum));
  for (std::uint64_t i = 0; i < n; ++i) {
    ++lines;
    (void)port.poll();
  }
  if (sum != n * (line.size() - 1))
    vtr::panic("a line is missing");
  stop.request_cancel();
  (void)port.poll();
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
