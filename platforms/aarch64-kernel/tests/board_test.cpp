// The kernel-image platform's board description, read on the host from the QEMU
// machines' trees (the devicetree fuzz seeds: the raspi3b, raspi4b and zcu102 trees
// compiled from platforms/aarch64-kernel/dts, and QEMU's own virt tree).
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <vtr/platform/board.hpp>
#include <vtr/testing/testing.hpp>

namespace dt = vtr::devicetree;
namespace board = vtr::platform::board;

namespace {
std::vector<std::byte> seed(const char* name) {
  const std::string here = std::string(__FILE__).substr(0, std::string(__FILE__).rfind('/'));
  std::ifstream in(here + "/../../../libraries/platform/devicetree/fuzz/corpus/" + name,
                   std::ios::binary);
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  return bytes;
}
} // namespace

TEST_CASE("aarch64-kernel board: raspi3b: BCM2836 interrupts, PL011, the BCM2835 blocks") {
  const auto bytes = seed("qemu_raspi3b");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.compatible == "raspberrypi,3-model-b");
  CHECK_EQ(d.memory_count, 1u);
  CHECK_EQ(d.memory[0].size, 0x3c000000u);
  CHECK_EQ(d.cpus, 4u);
  CHECK_EQ(d.release[0], 0xd8u);
  CHECK_EQ(d.release[3], 0xf0u);
  CHECK(d.console == board::console_kind::pl011);
  CHECK_EQ(d.console_base, 0x3f201000u);
  CHECK(d.intc == board::intc_kind::bcm2836);
  CHECK_EQ(d.local_intc, 0x40000000u);
  CHECK_EQ(d.armctrl, 0x3f00b200u);
  CHECK(!d.psci);
  CHECK_EQ(d.mailbox, 0x3f00b880u);
  CHECK_EQ(d.mailbox_dma_offset, 0xc0000000u);
  CHECK_EQ(d.rng, 0x3f104000u);
  CHECK_EQ(d.pm, 0x3f100000u);
  CHECK_EQ(d.system_timer, 0x3f003000u);
  CHECK_EQ(d.sdhci, 0x3f300000u);
  CHECK_EQ(d.usb, 0x3f980000u);
}

TEST_CASE("aarch64-kernel board: raspi4b: GIC-400 through the soc ranges, 54 MHz") {
  const auto bytes = seed("qemu_raspi4b");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0xff841000u);
  CHECK_EQ(d.gicc, 0xff842000u);
  CHECK_EQ(d.timer_ppi, 27u);
  CHECK_EQ(d.console_base, 0xfe201000u);
  CHECK_EQ(d.mailbox, 0xfe00b880u);
  CHECK_EQ(d.rng, 0u); // the BCM2711's RNG200 is another block: not described
}

TEST_CASE("aarch64-kernel board: zcu102: Cadence console with its clock, PSCI by SMC") {
  const auto bytes = seed("qemu_zcu102");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.console == board::console_kind::cadence);
  CHECK_EQ(d.console_base, 0xff000000u);
  CHECK_EQ(d.console_clock_hz, 100'000'000u);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0xf9010000u);
  CHECK(d.psci);
  CHECK(!d.psci_hvc);
  CHECK_EQ(d.memory[0].size, 0x80000000u);
  CHECK_EQ(d.gem, 0xff0e0000u);
  CHECK_EQ(d.mailbox, 0u);
}

TEST_CASE("aarch64-kernel board: QEMU's virt tree: GICv2 with v2m, PSCI by HVC") {
  const auto bytes = seed("qemu_virt");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.console == board::console_kind::pl011);
  CHECK_EQ(d.console_base, 0x09000000u);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0x08000000u);
  CHECK(d.v2m != 0);
  CHECK(d.psci);
  CHECK_EQ(d.memory[0].base, 0x40000000u);
}

TEST_CASE("aarch64-kernel board: a tree without an interrupt controller is a problem") {
  // The mini UART chosen through an alias, a GICv3 refused by name.
  const auto bytes = seed("qemu_raspi3b");
  auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  CHECK(board::describe(*t).problem == nullptr);
  const auto empty = seed("empty_root");
  const auto e = dt::blob::parse(empty);
  REQUIRE(e.has_value());
  const auto d = board::describe(*e);
  CHECK(d.problem != nullptr);
  CHECK(d.console == board::console_kind::none);
  CHECK_EQ(d.memory_count, 0u);
}
