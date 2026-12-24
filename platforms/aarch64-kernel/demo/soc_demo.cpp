// The BCM2837's SoC blocks of phase 13f on QEMU raspi3b, every address from the device
// tree:
// - board and SoC detection: the firmware's revision code decoded and checked against the
//   tree's compatibles and the CPU's MIDR; the customer OTP rows and the serial;
// - GPIO: take_gpio<17>() and take_gpio(n) as outputs read back through GPLEV, a pin's
//   claim refused twice, the function select read back, the pull's sequence (QEMU models
//   no pulls, pads, edge detection or GPIO interrupts: those are tested on the register
//   model only);
// - CPRMAN: the PLLs and the UART's generator read and checked against the tree's UART
//   clock, GP0 programmed and read back;
// - the temperature sensor, and the firmware's temperature, limit and throttling state;
// - the clocks and power domains the firmware owns;
// - the framebuffer: allocated through the property channel, drawn (four quadrants), read
//   back; with VTR_SOC_DEMO_SCREEN it then waits for one byte on the console while the
//   harness takes a screendump through the QEMU monitor and checks the pixels.
#include <array>
#include <cstdint>
#include <string_view>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/framebuffer.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/revision.hpp>
#include <vtr/bcm2835/thermal.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;
using namespace vtr::platform;

namespace {
using ull = unsigned long long;
using bus = regs::mmio_bus<>;
using fw_t = bcm2835::firmware<bus, aarch64::noncoherent_memory, platform::clock>;

alignas(64) std::uint32_t property_words[96];
bool ok = true;

void check(bool c, const char* what) {
  if (!c) {
    print("soc demo: FAILED: %s\n", what);
    ok = false;
  }
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

// A node's first reg as a mapped bus, or nothing.
std::optional<bus> map_node(const char* compatible, std::uint64_t size) {
  const auto n = node_of(compatible);
  const auto r = n ? tree().cpu_reg(*n, 0) : std::nullopt;
  if (!r || !map_mmio(phys_addr{r->address}, size)) {
    print("soc demo: no %s in the tree\n", compatible);
    return std::nullopt;
  }
  return bus(r->address);
}

void print_sv(const char* fmt, std::string_view s) {
  char buf[64];
  const std::size_t n = s.size() < sizeof buf - 1 ? s.size() : sizeof buf - 1;
  for (std::size_t i = 0; i < n; ++i)
    buf[i] = s[i];
  buf[n] = '\0';
  print(fmt, buf);
}

// --- board and SoC ---------------------------------------------------------------------
void board_check(fw_t& fw) {
  const auto code = fw.board_revision();
  check(code.has_value(), "board revision");
  if (!code)
    return;
  const auto r = bcm2835::decode_revision(*code);
  print_sv("board: %s, ", bcm2835::board_name(r.type));
  print_sv("%s, ", bcm2835::soc_name(r.soc));
  print("%u MB, revision 0x%06x\n", r.memory_mb, *code);
  const auto root = tree().root();
  const bool tree_board = root.compatible(bcm2835::board_compatible(r.type));
  const bool tree_soc = root.compatible(bcm2835::soc_compatible(r.soc));
  const std::uint32_t part = (VTR_AARCH64_MRS("midr_el1") >> 4) & 0xfffu;
  const bool cpu = part == bcm2835::soc_core_part(r.soc);
  print("board: the tree %s the board and %s the SoC; MIDR part 0x%03x %s\n",
        tree_board ? "names" : "does not name", tree_soc ? "names" : "does not name", part,
        cpu ? "matches" : "does not match");
  check(tree_board && tree_soc && cpu, "board detection");
  const auto m = bcm2835::check_board(r, bcm2835::board_type::pi3_b, bcm2835::soc::bcm2837);
  print_sv("board: built for a Raspberry Pi 3 Model B: running on %s\n", bcm2835::match_name(m));
  check(m == bcm2835::board_match::same_board, "the composition's board");
  std::array<std::uint32_t, bcm2835::customer_otp_rows> otp{};
  const auto o = fw.customer_otp(0, otp);
  check(o.has_value(), "customer OTP");
  if (o)
    print("otp: customer rows 0x%08x 0x%08x .. 0x%08x (%u rows)\n", otp[0], otp[1], otp[7],
          bcm2835::customer_otp_rows);
  if (const auto s = fw.board_serial())
    print("otp: serial 0x%016llx\n", static_cast<ull>(*s));
}

// --- GPIO ------------------------------------------------------------------------------
void gpio_check() {
  const auto b = map_node("brcm,bcm2835-gpio", 0x1000);
  if (!b) {
    ok = false;
    return;
  }
  bcm2835::gpio_bank<bus> bank(*b);
  auto led = bank.take_output<17>(false);
  check(led.has_value(), "take_output<17>");
  if (!led)
    return;
  const bool low = !led->read();
  led->write(true);
  const bool high = led->read();
  led->write(false);
  check(low && high && !led->read(), "pin 17's level");
  check(bank.function(17) == gpio::result<bcm2835::gpio_function>(bcm2835::gpio_function::output),
        "pin 17 is an output");
  check(bank.take_gpio<17>().error() == gpio::error::in_use, "pin 17 claimed once");
  auto p27 = bank.take_output(27, true);
  check(p27.has_value() && p27->read(), "take_output(27)");
  if (p27)
    p27->write(false);
  check(p27 && !p27->read(), "pin 27 low");
  check(bank.take_gpio(54).error() == gpio::error::invalid_argument, "pin 54 refused");
  // GPCLK0 is GPIO 4's ALT0.
  check(bank.select(gpio::static_index<4>{}, bcm2835::gpio_function::alt0).has_value() &&
            *bank.function(4) == bcm2835::gpio_function::alt0,
        "pin 4 at ALT0");
  check(bank.configure_pad(gpio::static_index<22>{}, {.pull = gpio::pull::up}).has_value(),
        "pin 22 pulled up");
  print("gpio: pin 17 (take_gpio<17>) and pin 27 (take_gpio(27)) driven high and low, read "
        "back; pin 4 at ALT0; pin 22 pulled up\n");
}

// --- CPRMAN ----------------------------------------------------------------------------
void clocks_check() {
  const auto n = node_of("brcm,bcm2835-cprman");
  const auto osc = n ? tree().clock_rate(*n, 0) : std::nullopt;
  const auto b = map_node("brcm,bcm2835-cprman", 0x2000);
  if (!b || !osc) {
    ok = false;
    return;
  }
  bcm2835::cprman<bus> c(*b, static_cast<std::uint32_t>(*osc));
  const auto plld = c.pll_rate(bcm2835::plls::d);
  const auto per = c.channel_rate(bcm2835::pll_channels::plld_per);
  const auto uart = c.rate(bcm2835::clocks::uart);
  print("cprman: crystal %llu Hz, PLLD %llu Hz, PLLD per %llu Hz, UART %llu Hz, TSENS %llu Hz\n",
        static_cast<ull>(*osc), static_cast<ull>(plld), static_cast<ull>(per),
        static_cast<ull>(uart), static_cast<ull>(c.rate(bcm2835::clocks::tsens)));
  // The UART generator's rate is the tree's UART clock (the PL011's first clock).
  std::optional<std::uint64_t> tree_uart;
  if (const auto u = node_of("arm,pl011"))
    tree_uart = tree().clock_rate(*u, 0);
  check(tree_uart && uart + 1000 > *tree_uart && uart < *tree_uart + 1000,
        "the UART clock agrees with the tree");
  const auto g = c.set_rate(bcm2835::clocks::gp0, bcm2835::clock_source::osc, 1'000'000, 0);
  check(g.has_value(), "GP0 programmed");
  const auto s = c.state(bcm2835::clocks::gp0);
  check(s.enabled && s.source == bcm2835::clock_source::osc && s.divisor == (19u << 12),
        "GP0's registers");
  print("cprman: GP0 at %llu Hz from the crystal (divisor 0x%06x), BUSY %s\n",
        static_cast<ull>(c.rate(bcm2835::clocks::gp0)), s.divisor, s.busy ? "set" : "clear");
  const auto g2 = c.set_rate(bcm2835::clocks::gp0, bcm2835::clock_source::plld, 25'000'000, 1);
  check(g2 && *g2 == c.rate(bcm2835::clocks::gp0), "GP0 reprogrammed while running");
  check(c.stop(bcm2835::clocks::gp0).has_value() && c.rate(bcm2835::clocks::gp0) == 0,
        "GP0 stopped");
  check(c.set_rate(bcm2835::clocks::vpu, bcm2835::clock_source::pllc, 1).error() ==
            bcm2835::clock_error::unsupported,
        "the VPU's clock is the firmware's");
}

// --- temperature and throttling ---------------------------------------------------------
void thermal_check(fw_t& fw) {
  const auto b = map_node("brcm,bcm2837-thermal", 0x8);
  if (!b) {
    ok = false;
    return;
  }
  bcm2835::thermal<bus> t(*b, bcm2835::thermal_bcm2837);
  const bool started = t.init();
  const auto mc = t.read();
  check(mc.has_value(), "the sensor's reading");
  const auto fwt = fw.temperature();
  const auto lim = fw.max_temperature();
  const auto thr = fw.throttled();
  check(fwt && lim && thr, "the firmware's temperature and throttling");
  if (mc && fwt && lim && thr)
    print("thermal: sensor %d.%03d C (%s), firmware %u.%03u C, limit %u.%03u C, throttled 0x%x\n",
          *mc / 1000, *mc % 1000, started ? "started here" : "started by the firmware", *fwt / 1000,
          *fwt % 1000, *lim / 1000, *lim % 1000, thr->raw);
}

// --- the firmware's clocks and power domains --------------------------------------------
void firmware_clocks(fw_t& fw) {
  namespace id = bcm2835::clock_id;
  const auto arm = fw.clock_rate(id::arm);
  const auto max = fw.max_clock_rate(id::arm);
  const auto set = fw.set_clock_rate(id::arm, 1'200'000'000);
  const auto st = fw.clock_state(id::uart);
  check(arm && max && set && st && st->on && st->exists, "the firmware's clocks");
  if (arm && max && set)
    print("firmware clocks: ARM %u Hz (max %u), set to %u Hz; UART on\n", *arm, *max, *set);
  check(fw.set_clock_state(id::uart, true).has_value(), "the UART clock on");
  namespace dev = bcm2835::power_device;
  check(fw.set_power_domain(dev::usb_hcd, true).has_value(), "the USB domain on");
  const auto ps = fw.power_state(dev::usb_hcd);
  print("firmware power: USB domain on; its state %s\n",
        ps ? (ps->on ? "on" : "off")
           : (ps.error().what == bcm2835::firmware_error::kind::property
                  ? "not answered (QEMU has no GET_POWER_STATE)"
                  : "failed"));
}

// --- the framebuffer --------------------------------------------------------------------
bcm2835::fb_info fb{};
volatile std::uint32_t* pixels = nullptr;

bool framebuffer_check(fw_t& fw) {
  const auto& b = info().board;
  std::uint64_t arm_end = 0;
  for (unsigned i = 0; i < b.memory_count; ++i)
    if (b.memory[i].base + b.memory[i].size > arm_end)
      arm_end = b.memory[i].base + b.memory[i].size;
  const auto soc = tree().find_path("/soc");
  const auto registers = soc ? soc->range(0) : std::nullopt;
  check(registers.has_value(), "the tree says where the peripherals are");
  if (!registers)
    return false;
  const auto i =
      bcm2835::allocate_framebuffer(fw, {.width = 640, .height = 480},
                                    {.arm_memory_end = arm_end, .peripherals = registers->parent});
  check(i.has_value(), "framebuffer allocated");
  if (!i) {
    print("framebuffer: error %u\n", static_cast<unsigned>(i.error().what));
    return false;
  }
  fb = *i;
  print("framebuffer: %ux%u, %u bits, pitch %u, at 0x%llx (bus 0x%08x), %u bytes\n", fb.width,
        fb.height, fb.depth, fb.pitch, static_cast<ull>(fb.phys), fb.bus_address, fb.size);
  pixels = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{fb.phys}, fb.size));
  check(pixels != nullptr, "framebuffer mapped");
  if (!pixels)
    return false;
  // Quadrants: red, green / blue, white.
  const std::uint32_t colors[4] = {fb.pixel(255, 0, 0), fb.pixel(0, 255, 0), fb.pixel(0, 0, 255),
                                   fb.pixel(255, 255, 255)};
  for (std::uint32_t y = 0; y < fb.height; ++y)
    for (std::uint32_t x = 0; x < fb.width; ++x)
      pixels[fb.offset(x, y) / 4] = colors[(y >= fb.height / 2) * 2 + (x >= fb.width / 2)];
  check(pixels[fb.offset(10, 10) / 4] == colors[0] &&
            pixels[fb.offset(fb.width - 1, fb.height - 1) / 4] == colors[3],
        "framebuffer read back");
  check(bcm2835::blank_framebuffer(fw, false).has_value(), "framebuffer unblanked");
  print("framebuffer: drawn and read back\n");
  return true;
}

#ifdef VTR_SOC_DEMO_SCREEN
// One byte on the console's PL011 (polled; at most 30 s): the harness's go-ahead after
// its screendump.
bool wait_for_byte() {
  const auto base = info().board.console_base;
  if (!base)
    return false;
  const auto* r = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{base}, 0x1000));
  clock c;
  const auto end = c.now().ns + 30'000'000'000ll;
  while (c.now().ns < end) {
    if ((r[0x18 / 4] & (1u << 4)) == 0) { // RXFE clear: a byte
      (void)r[0];
      return true;
    }
  }
  return false;
}
#endif
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& b = info().board;
  if (!b.mailbox || !map_mmio(phys_addr{b.mailbox}, 0x40)) {
    print("soc demo: no mailbox\n");
    return 1;
  }
  fw_t fw(bus(b.mailbox), property_words, b.mailbox_dma_offset);
  board_check(fw);
  gpio_check();
  clocks_check();
  thermal_check(fw);
  firmware_clocks(fw);
  if (framebuffer_check(fw)) {
#ifdef VTR_SOC_DEMO_SCREEN
    print("framebuffer: ready for a screendump\n");
    check(wait_for_byte(), "the harness's go-ahead");
#endif
    check(bcm2835::release_framebuffer(fw).has_value(), "framebuffer released");
  }
  if (ok)
    print("soc demo ok\n");
  return ok ? 0 : 1;
}
