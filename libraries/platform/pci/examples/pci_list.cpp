// Lists the PCI devices of a machine: who is there, behind which bridge, and how fast the link
// is. The machine is the file that `lspci -xxx` wrote on it.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>

namespace pci = vtr::pci;

// The way to the registers. Two functions are all that the library wants of it.
class saved_machine {
public:
  explicit saved_machine(std::istream& in) {
    std::vector<unsigned>* registers = nullptr;
    for (std::string line; std::getline(in, line);) {
      unsigned domain = 0, bus = 0, device = 0, function = 0; // a machine with several says which
      if (std::sscanf(line.c_str(), "%x:%x.%x", &bus, &device, &function) == 3 ||
          std::sscanf(line.c_str(), "%x:%x:%x.%x", &domain, &bus, &device, &function) == 4) {
        registers = domain == 0 ? &functions_[bus << 8 | device << 3 | function] : nullptr;
      } else if (registers) {
        std::istringstream bytes(line.substr(line.find(':') + 1));
        for (unsigned byte = 0; bytes >> std::hex >> byte;)
          registers->push_back(byte);
      }
    }
  }

  std::uint32_t read32(pci::address a, std::uint16_t offset) const {
    const auto found = functions_.find(unsigned{a.bus} << 8 | a.device << 3 | a.function);
    if (found == functions_.end() || offset + 4u > found->second.size())
      return 0xffff'ffff; // as when nothing answers
    const unsigned* byte = &found->second[offset];
    return byte[0] | byte[1] << 8 | byte[2] << 16 | byte[3] << 24;
  }
  void write32(pci::address, std::uint16_t, std::uint32_t) {} // it is only a file
  bool empty() const { return functions_.empty(); }

private:
  std::map<unsigned, std::vector<unsigned>> functions_;
};

std::string_view kind(std::uint8_t class_code) {
  switch (class_code) {
  case 0x01:
    return "storage";
  case 0x02:
    return "network";
  case 0x03:
    return "display";
  case 0x06:
    return "bridge";
  default:
    return "other";
  }
}

int main(int argc, char** argv) {
  std::ifstream file(argc == 2 ? argv[1] : "");
  saved_machine machine(file);
  if (machine.empty()) {
    std::println("usage: pci_list FILE, with what lspci -xxx has written");
    return 1;
  }

  pci::enumerate(machine, [](pci::device<saved_machine>& device) {
    const pci::address at = device.addr();
    std::print("{:02x}:{:02x}.{}  {:04x}:{:04x}  {}", at.bus, at.device, at.function,
               device.vendor(), device.device_id(), kind(device.class_code()));
    if (device.header_type() == 1)
      std::print(" to bus {}", device.read8(pci::reg::secondary_bus));
    if (const auto link = pci::read_link(device))
      std::print(", x{} at {} GT/s", link->width, pci::speed_mtps(link->speed) / 1000.0);
    if (pci::msix_info vectors; device.read_msix(vectors))
      std::print(", interrupts: {}", vectors.table_size);
    std::println("");
  });
}
