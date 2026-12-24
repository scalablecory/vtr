// Keeps a text in an AT24C32, a 4 KiB memory on I2C that needs no power to remember, and
// breaks the bus under it to see what is left.
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: driver
template <sb::i2c_endpoint Bus, sb::delay Delay>
class at24c32 {
public:
  static constexpr std::size_t size = 4096, page = 32;
  at24c32(Bus& bus, Delay& delay) : bus_(bus), delay_(delay) {}

  sb::result<void> write(std::size_t address, std::span<const std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    while (!data.empty()) {
      // Past the end of a page the chip goes on at its start, so stop there.
      const std::size_t count = std::min(data.size(), page - address % page);
      std::array<std::uint8_t, 2 + page> out{byte(address >> 8), byte(address)};
      std::ranges::copy(data.first(count), out.begin() + 2);
      if (const auto sent = when_ready([&] { return bus_.write(std::span(out).first(2 + count)); });
          !sent)
        return sent;
      address += count;
      data = data.subspan(count);
    }
    return {};
  }

  sb::result<void> read(std::size_t address, std::span<std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    const std::array<std::uint8_t, 2> from{byte(address >> 8), byte(address)};
    return when_ready([&] { return bus_.write_read(from, data); });
  }

private:
  static std::uint8_t byte(std::size_t v) { return static_cast<std::uint8_t>(v); }

  // While it stores a page the chip refuses its address, for 10 ms at most (t_WR).
  sb::result<void> when_ready(auto transaction) {
    for (int ms = 0;; ++ms) {
      const sb::bus_result<void> done = transaction();
      if (done || done.error() != sb::bus_error::nak_address || ms == 10)
        return done.transform_error(sb::to_device_error);
      delay_.wait_us(1000);
    }
  }

  Bus& bus_;
  Delay& delay_;
};
// guide: end

// guide: chip
struct at24c32_model final : sb::sim::i2c_target {
  explicit at24c32_model(const sb::sim::clock& c) : clock(c) { memory.fill(0xff); }
  const sb::sim::clock& clock;
  std::array<std::uint8_t, 4096> memory;
  std::uint64_t busy_until = 0;
  std::size_t at = 0;  // the next byte's address
  std::size_t got = 0; // bytes written to it in this transaction

  bool start(bool read) noexcept override {
    if (!read)
      got = 0;
    return clock.now_us() >= busy_until; // false: the address is not acknowledged
  }
  bool write(std::uint8_t byte) noexcept override {
    if (got++ < 2) {
      at = (at << 8 | byte) % memory.size();
    } else {
      memory[at] = byte;
      at = at / 32 * 32 + (at + 1) % 32; // round and round in the page
    }
    return true;
  }
  std::uint8_t read() noexcept override {
    const std::uint8_t byte = memory[at];
    at = (at + 1) % memory.size();
    return byte;
  }
  void stop() noexcept override { // now it stores what it got
    if (got > 2)
      busy_until = clock.now_us() + 5000;
    got = 0;
  }
};
// guide: end

const char* say(sb::device_error why) {
  switch (why) {
  case sb::device_error::nak_address:
    return "no answer";
  case sb::device_error::out_of_range:
    return "does not fit";
  default:
    return "the bus failed";
  }
}

// guide: keep
// Stores a text, and says what the memory holds afterwards.
void keep(auto& memory, std::size_t address, std::string_view text) {
  const std::vector<std::uint8_t> bytes(text.begin(), text.end());
  const auto wrote = memory.write(address, bytes);
  std::printf("write: %s\n", wrote ? "ok" : say(wrote.error()));

  std::vector<std::uint8_t> back(text.size());
  const auto read = memory.read(address, back);
  std::printf("read:  %s\n", read ? std::string(back.begin(), back.end()).c_str() //
                                  : say(read.error()));
}
// guide: end

int main() {
  // guide: bench
  sb::sim::clock clock; // time stands still but for the waits, and is the delay too
  sb::sim::i2c_controller<1> bus;
  at24c32_model part(clock);
  bus.attach(0x57, part);

  sb::i2c_device wires(bus, 0x57);
  at24c32 memory(wires, clock);
  keep(memory, 20, "a text that goes on in the next page"); // 20 + 36 > 32
  // guide: end

  // guide: faults
  // The wire comes off in the second page, after the two address bytes and ten more.
  bus.inject(
      {.transaction = bus.transactions() + 6, .at_byte = 12, .error = sb::bus_error::timeout});
  keep(memory, 20, "A TEXT THAT GOES ON IN THE NEXT PAGE");

  keep(memory, 4090, "too long");

  part.busy_until = ~0ull; // and now it never gets ready
  const std::uint64_t before = clock.now_us();
  keep(memory, 20, "anything");
  std::printf("gave up twice in %d ms\n", static_cast<int>((clock.now_us() - before) / 1000));
  // guide: end
}
