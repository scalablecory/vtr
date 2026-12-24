// Tests the sender against a serial port that is slower than the program: a model whose FIFO
// fills up. Then three mistakes that the simulated chip notices.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

struct data : reg<0x00, std::uint32_t, access::wo> {};
struct flags : reg<0x18, std::uint32_t, access::ro> {
  using fifo_full = field<flags, 5, 1, access::ro, bool>;
};

bool send(auto& uart, std::string_view text) {
  for (const unsigned char c : text) {
    for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)
      if (looks == 1'000'000)
        return false;
    uart.template write<data>(c);
  }
  return true;
}

// guide: model
// A UART with a FIFO of 32 bytes, of which one goes out in the time of ten looks at the flags.
struct uart_model {
  sim_space<2> chip;
  std::string line; // what went into the FIFO
  int queued = 0, looks = 0, lost = 0;

  uart_model() {
    chip.add<data>(0, nullptr, &take, this);
    chip.add<flags>(0, &look, nullptr, this);
  }
  uart_model(const uart_model&) = delete; // the chip holds a pointer to it

private:
  static void take(void* self, sim_space<2>::slot&, std::uint64_t byte) noexcept {
    auto& port = *static_cast<uart_model*>(self);
    if (port.queued == 32) {
      ++port.lost;
      return;
    }
    ++port.queued;
    port.line += static_cast<char>(byte);
  }
  static std::uint64_t look(void* self, sim_space<2>::slot&) noexcept {
    auto& port = *static_cast<uart_model*>(self);
    if (++port.looks % 10 == 0 && port.queued > 0)
      --port.queued;
    return flags::fifo_full::encode(port.queued == 32);
  }
};
// guide: end

const char* text_of(fault_kind kind) {
  switch (kind) {
  case fault_kind::none:
    return "no fault";
  case fault_kind::unmapped:
    return "no register there";
  case fault_kind::width:
    return "another width than the register's";
  case fault_kind::read_write_only:
    return "a read of a write-only register";
  case fault_kind::write_read_only:
    return "a write of a read-only register";
  }
  return "?";
}

int main() {
  const std::string page(200, 'x');

  // guide: test
  uart_model port;
  block uart(port.chip.bus());
  const bool sent = send(uart, page);
  std::println("{}: {} bytes arrived, {} lost, {} looks", sent ? "sent" : "stuck", port.line.size(),
               port.lost, port.looks);

  uart_model hasty; // the same without a look at the flags
  block unchecked(hasty.chip.bus());
  for (const unsigned char c : page)
    unchecked.write<data>(c);
  std::println("in haste: {} bytes arrived, {} lost", hasty.line.size(), hasty.lost);
  // guide: end

  // guide: faults
  struct misplaced : reg<0x1c, std::uint32_t, access::ro> {}; // the flags are at 0x18
  const std::uint32_t nothing = uart.read<misplaced>().raw();
  uart.bus().write<std::uint32_t>(flags::offset, 0);
  uart.bus().read<std::uint8_t>(data::offset);

  const sim_fault first = port.chip.first_fault();
  std::println("{} faults; the first at +{:02x}: {}, read as {:08x}", port.chip.faults(),
               first.offset, text_of(first.kind), nothing);
  // guide: end
}
