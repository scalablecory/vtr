// A weather station writes a line to its card every hour, into a file that a PC can open. Its
// owner takes the card out when he likes, and puts it back, or another one.
#include <cstdio>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

// guide: hour
// A name that no other program gives a file: by it the drive knows a card of this station.
constexpr const char* file = "/cellar-weather.csv";

// One hour. Between two of them nothing is remembered of the card.
vtr::task<void> hour(auto& drive, std::string line) {
  try {
    co_await drive.append(file, line + "\n");
    std::printf("%s written\n", line.c_str());
  } catch (const vtr::failure& e) {
    std::printf("%s lost: %s\n", line.c_str(), e.what());
  }
  if (const auto repaired = drive.last_repair())
    std::printf("repaired the card: %u files lost their end\n", repaired->tails);
}
// guide: end

// guide: person
// Only when a person has said that the card is theirs. It erases nothing.
vtr::task<void> it_is_mine(auto& drive) {
  try {
    co_await drive.repair();
  } catch (const vtr::failure& e) {
    std::printf("not repaired: %s\n", e.what());
  }
}

// Only when a person has said that the card may be erased.
vtr::task<void> make_new(auto& drive) {
  try {
    co_await drive.erase_and_format({.label = "WEATHER"});
  } catch (const vtr::failure& e) {
    std::printf("not formatted: %s\n", e.what());
  }
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sd::testing::sim_card in_slot({.blocks = 8192});
  // guide: drive
  vtr::sd::testing::sim_host slot(in_slot); // on a board, a driver from hal/
  vtr::sd::card card(slot, loop);
  // Looks for the card, its partition and its volume at each call. It repairs a card without
  // being told to only if this file is on it.
  vtr::fat::drive drive(card, {.ours = file});
  // guide: end
  const auto run = [&](vtr::task<void> work) {
    vtr::exec::run(loop, std::move(work), world, slot);
  };
  const auto put_back = [&] {
    in_slot.removed = false;
    in_slot.power_cycle();
  };

  run(hour(drive, "7:00,4")); // nothing on it, not even a volume
  run(make_new(drive));
  in_slot.removed_after_writes = 2; // pulled during the very first line
  run(hour(drive, "8:00,5"));
  put_back();
  run(hour(drive, "9:00,6")); // this station made it: no question
  in_slot.removed = true;
  run(hour(drive, "10:00,6"));
  put_back();
  run(hour(drive, "11:00,7"));

  // Now a card from a shop, which comes with a volume, and is pulled during its first line.
  vtr::fat::drive shop(card);
  run(make_new(shop));
  in_slot.removed_after_writes = 2;
  run(hour(drive, "12:00,8"));
  put_back();
  run(hour(drive, "13:00,9"));
  run(it_is_mine(drive));
  run(hour(drive, "14:00,9"));
}
