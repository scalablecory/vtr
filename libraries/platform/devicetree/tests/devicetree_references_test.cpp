// What a device names elsewhere in the tree: its interrupt controllers, through
// `interrupts`, `interrupts-extended` and an `interrupt-map`, and the rate of its clocks,
// where the tree says it.
#include "fdt_builder.hpp"

#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/testing/testing.hpp>

namespace dt = vtr::devicetree;
using dt::testing::builder;

namespace {
std::vector<std::byte> seed(const char* name) {
  std::ifstream in(std::string(VTR_DEVICETREE_CORPUS) + "/" + name, std::ios::binary);
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  return bytes;
}
} // namespace

TEST_CASE("devicetree: interrupts-extended names a controller for each interrupt") {
  const auto bytes = dt::testing::riscv_virt_like();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto plic = tree->find_path("/soc/plic");
  REQUIRE(plic.has_value());
  const auto hart0 = tree->find_path("/cpus/cpu@0/interrupt-controller");
  const auto hart1 = tree->find_path("/cpus/cpu@1/interrupt-controller");
  REQUIRE(hart0 && hart1);
  const auto first = tree->interrupt(*plic, 0), last = tree->interrupt(*plic, 3);
  REQUIRE(first && last);
  CHECK(first->provider == *hart0);
  CHECK_EQ(first->count, 1u);
  CHECK_EQ(first->cells[0], 11u); // machine external
  CHECK(last->provider == *hart1);
  CHECK_EQ(last->cells[0], 9u); // supervisor external
  CHECK(!tree->interrupt(*plic, 4));
  // The UART's goes to the PLIC, through interrupt-parent.
  const auto uart = tree->interrupt(*tree->find_path("/soc/serial"), 0);
  REQUIRE(uart.has_value());
  CHECK(uart->provider == *plic);
  CHECK_EQ(uart->cells[0], 10u);
}

TEST_CASE("devicetree: interrupts-extended comes before interrupts, and says so alone") {
  builder t;
  t.begin("").prop_cells("interrupt-parent", {1});
  t.begin("gic").prop_cells("phandle", {1}).prop_cells("#interrupt-cells", {3}).end();
  t.begin("pic").prop_cells("phandle", {2}).prop_cells("#interrupt-cells", {2}).end();
  t.begin("odd").prop_cells("phandle", {3}).end(); // no #interrupt-cells
  t.begin("none").prop_cells("phandle", {4}).prop_cells("#interrupt-cells", {0}).end();
  t.begin("both")
      .prop_cells("interrupts", {0, 7, 4})
      .prop_cells("interrupts-extended", {2, 0xa, 8, 1, 0, 0xda, 4})
      .end();
  // A line that is not connected (phandle 0) keeps its place.
  t.begin("gap")
      .prop_cells("interrupts", {0, 7, 4})
      .prop_cells("interrupts-extended", {0, 2, 5, 1})
      .end();
  t.begin("cut").prop_cells("interrupts-extended", {2, 0xa}).end();
  t.begin("dangling").prop_cells("interrupts-extended", {9, 1, 2, 5, 1}).end();
  t.begin("cells").prop_cells("interrupts-extended", {3, 2, 5, 1}).end();
  t.begin("nocells").prop_cells("interrupts-extended", {4, 2, 5, 1}).end();
  t.end();
  const auto bytes = t.finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto line = [&](const char* path, std::size_t i) {
    return tree->interrupt(*tree->find_path(path), i);
  };
  const auto pic = line("/both", 0), gic = line("/both", 1);
  REQUIRE(pic && gic);
  CHECK(pic->provider.name() == "pic");
  CHECK_EQ(pic->count, 2u);
  CHECK_EQ(pic->cells[0], 0xau);
  CHECK_EQ(pic->cells[1], 8u);
  CHECK(gic->provider.name() == "gic");
  CHECK_EQ(gic->cells[1], 0xdau);
  CHECK(!line("/both", 2));
  CHECK(!line("/gap", 0)); // `interrupts` does not answer in its place
  const auto after = line("/gap", 1);
  REQUIRE(after.has_value());
  CHECK_EQ(after->cells[0], 5u);
  CHECK(!line("/cut", 0));
  for (const char* path : {"/dangling", "/cells"}) {
    CHECK(!line(path, 0));
    CHECK(!line(path, 1)); // where it begins is not known
  }
  CHECK(!line("/nocells", 0)); // a controller whose lines have no number
  CHECK(line("/nocells", 1).has_value());
}

TEST_CASE("devicetree: a device under an interrupt nexus gets the controller behind the map") {
  const auto bytes = dt::testing::vexpress_like();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto uart = tree->find_path("/bus/iofpga/serial");
  REQUIRE(uart.has_value());
  // The nearest node upwards with #interrupt-cells, before the root's interrupt-parent.
  CHECK(tree->interrupt_parent(*uart) == tree->find_path("/bus"));
  const auto line = tree->interrupt(*uart, 0);
  REQUIRE(line.has_value());
  CHECK(line->provider.compatible("arm,cortex-a15-gic"));
  CHECK_EQ(line->count, 3u);
  CHECK_EQ(line->cells[0], 0u);
  CHECK_EQ(line->cells[1], 5u);
  CHECK_EQ(line->cells[2], 4u);
  // Two lines that the map does not have: no answer, not the nexus's own numbers.
  const auto card = tree->find_path("/bus/iofpga/mmci");
  REQUIRE(card.has_value());
  CHECK(!tree->interrupt(*card, 0));
  CHECK(!tree->interrupt(*card, 1));
}

TEST_CASE("devicetree: a nexus tells devices apart by their unit address") {
  builder t;
  t.begin("");
  t.begin("gic").prop_cells("phandle", {1}).prop_cells("#interrupt-cells", {1}).end();
  t.begin("nexus")
      .prop_cells("phandle", {2})
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {0x100, 1, 1, 40, 0x200, 1, 1, 41, 0, 1, 1, 42});
  t.begin("a@100").prop_cells("reg", {0x100, 0x10}).prop_cells("interrupts", {1}).end();
  t.begin("b@200").prop_cells("reg", {0x200, 0x10}).prop_cells("interrupts", {1}).end();
  t.begin("bare").prop_cells("interrupts", {1}).end(); // no reg: address 0
  t.end();
  t.begin("far").prop_cells("reg", {0, 0x100, 1}).prop_cells("interrupts-extended", {2, 1}).end();
  // A nexus behind a nexus: the first one's answer is not a controller's.
  t.begin("outer")
      .prop_cells("phandle", {3})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {1, 2, 0x100, 1});
  t.begin("deep").prop_cells("interrupts", {1}).end();
  t.end();
  t.begin("wide") // four address cells: more than a map can be read with
      .prop_cells("#address-cells", {4})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {0, 0, 0, 0, 1, 1, 40});
  t.begin("in").prop_cells("reg", {0, 0, 0, 0, 1}).prop_cells("interrupts", {1}).end();
  t.end().end();
  const auto bytes = t.finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto line = [&](const char* path) -> std::optional<std::uint32_t> {
    const auto s = tree->interrupt(*tree->find_path(path), 0);
    if (!s || s->provider.name() != "gic")
      return std::nullopt;
    return s->cells[0];
  };
  CHECK(line("/nexus/a") == 40u);
  CHECK(line("/nexus/b") == 41u);
  CHECK(line("/nexus/bare") == 42u);
  CHECK(line("/far") == 42u); // the first cell of its reg, whatever its parent's counts
  CHECK(!tree->interrupt(*tree->find_path("/outer/deep"), 0));
  CHECK(!tree->interrupt(*tree->find_path("/wide/in"), 0));
}

TEST_CASE("devicetree: interrupt parents that lead in a circle or nowhere give no answer") {
  builder t;
  t.begin("").prop_cells("#interrupt-cells", {1});
  // Not the root's lines in place of what the node names.
  t.begin("lost").prop_cells("interrupt-parent", {9}).prop_cells("interrupts", {1}).end();
  t.begin("a").prop_cells("phandle", {1}).prop_cells("interrupt-parent", {2}).end();
  t.begin("b").prop_cells("phandle", {2}).prop_cells("interrupt-parent", {1}).end();
  t.end();
  const auto bytes = t.finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK(!tree->interrupt_parent(*tree->find_path("/a")));
  CHECK(!tree->interrupt_parent(*tree->find_path("/lost")));
  CHECK(!tree->interrupt(*tree->find_path("/lost"), 0));
}

TEST_CASE("devicetree: raspi3b: the rate behind the clock manager is not known") {
  const auto bytes = seed("raspi3b_cprman"); // platforms/aarch64-kernel/dts/raspi3b.dts
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto sensor = tree->find_path("/soc/thermal");
  REQUIRE(sensor.has_value());
  const auto clock = tree->clock(*sensor, 0);
  REQUIRE(clock.has_value());
  CHECK(clock->provider.compatible("brcm,bcm2835-cprman"));
  CHECK_EQ(clock->cells[0], 27u);
  CHECK(!tree->clock_rate(*sensor, 0)); // not the crystal's 19.2 MHz
  // The manager's own clock is that crystal, and the AUX block only switches.
  CHECK(tree->clock_rate(clock->provider, 0) == 19'200'000u);
  CHECK(tree->clock_rate(*tree->resolve("serial1"), 0) == 250'000'000u);
}

TEST_CASE("devicetree: clock rates: fixed, switched and divided clocks, and no guess") {
  builder source;
  source.begin("");
  const auto provider = [&](const char* name, std::uint32_t phandle, const char* compatible,
                            std::uint32_t cells) -> builder& {
    return source.begin(name)
        .prop_cells("phandle", {phandle})
        .prop_strings("compatible", compatible)
        .prop_cells("#clock-cells", {cells});
  };
  provider("osc", 1, "fixed-clock", 0).prop_cells("clock-frequency", {24'000'000}).end();
  provider("wide", 2, "fixed-clock", 0).prop_cells("clock-frequency", {2, 0}).end();
  provider("gate", 3, "gpio-gate-clock", 0).prop_cells("clocks", {1}).end();
  provider("half", 4, "fixed-factor-clock", 0)
      .prop_cells("clocks", {3})
      .prop_cells("clock-div", {2})
      .prop_cells("clock-mult", {1})
      .end();
  provider("triple", 5, "fixed-factor-clock", 0)
      .prop_cells("clocks", {4})
      .prop_cells("clock-div", {5})
      .prop_cells("clock-mult", {3})
      .end();
  // Its frequency says nothing of one output among several.
  provider("synth", 6, "silabs,si5351a", 1).prop_cells("clock-frequency", {400'000}).end();
  provider("mux", 7, "gpio-mux-clock", 0).prop_cells("clocks", {1, 2}).end();
  provider("by-zero", 8, "fixed-factor-clock", 0)
      .prop_cells("clocks", {1})
      .prop_cells("clock-div", {0})
      .prop_cells("clock-mult", {1})
      .end();
  provider("no-mult", 9, "fixed-factor-clock", 0)
      .prop_cells("clocks", {1})
      .prop_cells("clock-div", {2})
      .end();
  provider("huge", 10, "fixed-factor-clock", 0)
      .prop_cells("clocks", {2})
      .prop_cells("clock-div", {1})
      .prop_cells("clock-mult", {0xffffffff})
      .end();
  provider("bad", 11, "fixed-clock", 0).prop("clock-frequency", "ab", 2).end();
  provider("loop", 12, "gpio-gate-clock", 0).prop_cells("clocks", {12}).end();
  source.begin("dev")
      .prop_cells("clocks", {1, 2, 3, 4, 5, 6, 0, 7, 8, 9, 0, 1, 10, 11, 12})
      .end()
      .end();
  const auto bytes = source.finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  const auto rate = [&](std::size_t i) { return tree->clock_rate(*tree->find_path("/dev"), i); };
  CHECK(rate(0) == 24'000'000u);
  CHECK(rate(1) == 0x2'0000'0000u);
  CHECK(rate(2) == 24'000'000u);
  CHECK(rate(3) == 12'000'000u);
  CHECK(rate(4) == 7'200'000u);
  CHECK(!rate(5)); // synth <0>: a controller
  CHECK(!rate(6)); // mux
  CHECK(!rate(7)); // divides by zero
  CHECK(!rate(8)); // no multiplier
  CHECK(!rate(9)); // phandle 0: not connected
  CHECK(rate(10) == 24'000'000u);
  CHECK(!rate(11)); // past 64 bits
  CHECK(!rate(12));
  CHECK(!rate(13));
}
