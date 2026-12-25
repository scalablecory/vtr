// Target program (decision 0245, proposed): it is not built, and `fat::drive` does not exist yet.
//
// A weather station writes a line to its card every hour, into a file that a PC can open. Its
// owner takes the card out when he likes, and puts it back, or another one.
#include <cstdio>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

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

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sd::testing::sim_card in_slot({.blocks = 8192});
  vtr::sd::testing::sim_host slot(in_slot); // on a board, a driver from hal/
  vtr::sd::card card(slot, loop);
  // Looks for the card, its partition and its volume at each call. It repairs a card without
  // being told to only if this file is on it.
  vtr::fat::drive drive(card, {.ours = file});
  const auto put_back = [&] {
    in_slot.removed = false;
    in_slot.power_cycle();
  };

  vtr::exec::run(loop, hour(drive, "7:00,4"), world, slot); // nothing on it, not even a volume
  vtr::exec::run(loop, make_new(drive), world, slot);
  in_slot.remove_after_writes = 2; // pulled during the very first line
  vtr::exec::run(loop, hour(drive, "8:00,5"), world, slot);
  put_back();
  vtr::exec::run(loop, hour(drive, "9:00,6"), world, slot); // this station made it: no question
  in_slot.removed = true;
  vtr::exec::run(loop, hour(drive, "10:00,6"), world, slot);
  put_back();
  vtr::exec::run(loop, hour(drive, "11:00,7"), world, slot);

  // Now a card from a shop, which comes with a volume, and is pulled during its first line.
  vtr::fat::drive shop(card);
  vtr::exec::run(loop, make_new(shop), world, slot);
  in_slot.remove_after_writes = 2;
  vtr::exec::run(loop, hour(drive, "12:00,8"), world, slot);
  put_back();
  vtr::exec::run(loop, hour(drive, "13:00,9"), world, slot);
  vtr::exec::run(loop, it_is_mine(drive), world, slot);
  vtr::exec::run(loop, hour(drive, "14:00,9"), world, slot);
}
// 7:00,4 lost: nothing known is on this disk: see that it is the right one
// 8:00,5 lost: no card or disk answers: see that it is in its place
// 9:00,6 written
// repaired the card: 0 files lost their end
// 10:00,6 lost: no card or disk answers: see that it is in its place
// 11:00,7 written
// 12:00,8 lost: no card or disk answers: see that it is in its place
// 13:00,9 lost: the card was pulled out while something was written, and nothing shows that it
//   is this program's: if it is yours, repair() it
// repaired the card: 0 files lost their end
// 14:00,9 written
