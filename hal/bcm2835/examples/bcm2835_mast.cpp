// The Pi on a mast of bcm2835_mast.hpp, on a PC: a model of the Pi's firmware, and one of the
// block that restarts the board.
#include "bcm2835_mast.hpp"

#include <array>
#include <cstdio>
#include <vtr/bcm2835/testing/firmware_model.hpp> // the models: only this file needs them
#include <vtr/bcm2835/testing/models.hpp>

namespace model = vtr::bcm2835::testing;

void show(const std::expected<mast::health, mast::pi::firmware_error>& now) {
  if (!now) {
    std::puts(mast::reason(now.error()));
    return;
  }
  std::printf("%.*s, %u MB, %d C%s\n", static_cast<int>(now->board.size()), now->board.data(),
              now->memory_mb, now->celsius, now->weak_supply ? ", weak power supply" : "");
}

int main() {
  // The bench: the firmware reads its questions from `memory`, and answers in it.
  alignas(64) static std::array<std::uint32_t, 32> memory{};
  model::test_memory::base = reinterpret_cast<std::uint8_t*>(memory.data());
  model::firmware_model answers;
  model::mailbox_model mailbox;
  mailbox.ram = model::test_memory::base;
  mailbox.ram_size = sizeof memory;
  mailbox.ram_bus = 0xc000'1000; // where the firmware sees address 0x1000, the memory's
  mailbox.firmware = [&](std::uint32_t* words, std::uint32_t count) { answers(words, count); };

  mast::pi::firmware<model::bus, model::test_memory> firmware(mailbox.s.bus(), memory, 0xc000'0000);
  show(mast::ask(firmware));
  answers.temperature_mc = 81'900;
  answers.throttle_sticky = 1u << 16; // the voltage was too low, a while ago
  show(mast::ask(firmware));
  answers.unknown_tags = true;
  show(mast::ask(firmware));
  mailbox.answer = false;
  show(mast::ask(firmware));

  model::pm_model chip;
  mast::pi::pm<model::bus> power(chip.s.bus());
  int round = 0;
  mast::work_guarded(power, [&] {
    ++round;
    const unsigned seconds = round == 3 ? 60 : 2; // the third one hangs
    chip.run(seconds * mast::pi::watchdog_ticks_per_s);
    std::printf("round %d: %s\n", round, chip.resets == 0 ? "done" : "the board restarts");
    return chip.resets == 0;
  });
}
