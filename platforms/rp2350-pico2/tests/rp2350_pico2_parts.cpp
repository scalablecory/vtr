// One small program for each part of a list, so that a build for the chip has each of them, and its
// size says what it takes: VTR_PART names it, and `lamp` is the program that every other is
// compared with (README.md, "What a part takes"). Built, never run.
#include <array>
#include <cstdint>
#include <vtr/adc/volts.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;

#define VTR_PART_lamp 0
#define VTR_PART_adc 1
#define VTR_PART_temperature 2
#define VTR_PART_spi 3
#define VTR_PART_text 4
#define VTR_PART_typing 5

namespace {

// Each program waits, and does its one thing where `lamp` does nothing.
template <class Step>
vtr::task<void> again(auto& time, auto& lamp, Step step) {
  for (;;) {
    co_await time.sleep_for(vtr::time::seconds(1));
    lamp.write(co_await step());
  }
}
[[maybe_unused]] vtr::task<bool> nothing() { co_return true; }
[[maybe_unused]] vtr::task<bool> ask_volts(auto& knob) {
  const auto volts = co_await vtr::adc::read_volts(knob);
  co_return volts.has_value() && *volts > 1;
}
[[maybe_unused]] vtr::task<bool> ask_celsius(auto& inside) {
  const auto degrees = co_await inside.read_celsius();
  co_return degrees.has_value() && *degrees > 30;
}
[[maybe_unused]] vtr::task<bool> ask_chip(auto& chip) {
  const auto got = co_await vtr::spi::command<3>(chip, 0x9f);
  co_return got.has_value() && (*got)[0] == std::byte{0xef};
}
[[maybe_unused]] vtr::task<bool> tell() {
  pico::say("again");
  co_return true;
}
[[maybe_unused]] vtr::task<bool> hear(auto& text) {
  pico::say("again");
  const auto line = co_await text.read_line();
  co_return line == "on";
}

#if VTR_PART == VTR_PART_adc
pico::computer computer(pico::led, pico::adc<26>);
#elif VTR_PART == VTR_PART_temperature
pico::computer computer(pico::led, pico::temperature);
#elif VTR_PART == VTR_PART_spi
pico::computer computer(pico::led, pico::spi<18, 19, 16, 17>);
#elif VTR_PART == VTR_PART_text || VTR_PART == VTR_PART_typing
pico::computer computer(pico::led, pico::usb_text);
#else
pico::computer computer(pico::led);
#endif

} // namespace

int vtr::platform::app_main() noexcept {
#if VTR_PART == VTR_PART_lamp
  auto [lamp] = computer.start();
  computer.run(again(computer.time(), lamp, [] { return nothing(); }));
#else
  auto [lamp, part] = computer.start();
#if VTR_PART == VTR_PART_adc
  computer.run(again(computer.time(), lamp, [&part] { return ask_volts(part); }));
#elif VTR_PART == VTR_PART_temperature
  computer.run(again(computer.time(), lamp, [&part] { return ask_celsius(part); }));
#elif VTR_PART == VTR_PART_spi
  auto chip = part.chip(17, 1'000'000);
  computer.run(again(computer.time(), lamp, [&chip] { return ask_chip(chip); }));
#elif VTR_PART == VTR_PART_text
  computer.run(again(computer.time(), lamp, [] { return tell(); }));
#else
  computer.run(again(computer.time(), lamp, [&part] { return hear(part); }));
#endif
#endif
  return 0;
}
