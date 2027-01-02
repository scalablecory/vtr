// The trial of the receive window over vtr's own TCP at both ends (decision 0297, step 2):
// uploads in virtual time over lines of a given speed, with a window that stays at 16 KiB and
// with the one that follows its reader. It prints the table of README.md; the checks say what
// must stay true of it.
#include <algorithm>
#include <cstdio>
#include <vector>
#include <vtr/tcp/testing/line.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// A line that carries so many bits in a second each way: a segment waits for those before it.
class paced_line : public tcp::testing::line {
public:
  paced_line(std::int64_t bits, time::duration each_way, double loss, std::uint32_t largest)
      : line({}, {}, 65536, largest, std::size_t{1} << 26, nullptr), // the sender never limits
        each_way_(each_way), bits_(bits) {
    trouble.loss = loss;
    listening = true;
    client.open_active(random::key{1, 2}, client_address, server_address, now);
  }

protected:
  void flush(int from) override {
    while (const auto out = ends()[from].next_output(now)) {
      constexpr std::int64_t headers = 78; // Ethernet with its gap, IPv4, TCP with timestamps
      const auto size = static_cast<std::int64_t>(out->payload_length) + headers;
      free_[from] = std::max(free_[from], now) + time::nanoseconds(size * 8'000'000'000 / bits_);
      trouble.latency = free_[from] - now + each_way_;
      emit(from, *out);
    }
  }

private:
  time::duration each_way_;
  std::int64_t bits_;
  time::instant free_[2]{}; // when the line has carried all that an end gave it
};

struct outcome {
  double megabytes_per_second = 0;
  std::size_t most_held = 0; // bytes of buffers with what nobody had read
};

outcome upload(std::int64_t bits, int milliseconds, double loss, std::size_t bytes,
               std::uint32_t largest) {
  paced_line wire(bits, time::microseconds(std::int64_t{milliseconds} * 500), loss, largest);
  const std::vector<std::byte> data(1 << 20);
  std::vector<std::byte> room(1 << 20);
  std::size_t written = 0, arrived = 0;
  outcome out;
  while (arrived < bytes) {
    written += wire.client.write(std::span(data).first(std::min(data.size(), bytes - written)));
    out.most_held =
        std::max<std::size_t>(out.most_held, wire.buffers.in_use() * wire.buffers.buffer_size());
    while (const std::size_t n = wire.server.read(room))
      arrived += n;
    if (arrived < bytes)
      REQUIRE(wire.step());
  }
  const double seconds = static_cast<double>(wire.now.since_epoch().count_us()) / 1e6;
  out.megabytes_per_second = static_cast<double>(bytes) / 1e6 / seconds;
  return out;
}

} // namespace

TEST_CASE("tcp upload trial: the window that follows its reader, beside one of 16 KiB") {
  std::puts(
      "| Line | Round trip | Lost | 16 KiB | Follows | Held, most |\n|---|---|---|---|---|---|");
  for (const int megabits : {100, 1000})
    for (const int milliseconds : {1, 20, 150})
      for (const double loss : {0.0, 0.0001, 0.01}) {
        // As much as the line carries in 2 s; where losses slow it down, a quarter.
        const std::size_t bytes =
            static_cast<std::size_t>(megabits) * (loss > 0.001 ? 62'500 : 250'000);
        const std::int64_t bits = std::int64_t{megabits} * 1'000'000;
        const outcome small = upload(bits, milliseconds, loss, bytes / 8, 16 * 1024);
        const outcome ours = upload(bits, milliseconds, loss, bytes, io::receive_window::most);
        std::printf("| %d Mbit/s | %d ms | %.2f %% | %.2f | %.2f | %.2f |\n", megabits,
                    milliseconds, loss * 100, small.megabytes_per_second, ours.megabytes_per_second,
                    static_cast<double>(ours.most_held) / 1e6);
        std::fflush(stdout);
        CHECK(ours.megabytes_per_second >= 0.95 * small.megabytes_per_second);
        if (loss == 0)
          CHECK(ours.most_held <= 2 * 4096u); // the reader keeps up
      }
}
