// A greenhouse writes its temperature every ten minutes, on a card that stays open between the
// lines. The gardener takes the card to a PC meanwhile, writes a note into the same file, and puts
// it back. The slot has no wire that tells of cards. The card, the PC and the day are simulated.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

// guide: hold
constexpr const char* log = "/greenhouse.csv";

vtr::task<void> write_down(auto& drive, auto& thermometer) {
  std::string lines; // those that are not safe on the card yet
  while (const auto line = co_await thermometer.next()) {
    lines += *line + "\n";
    try {
      if (!drive.is_open())
        co_await drive.open(); // and it stays open
      co_await drive.append(log, lines);
      std::printf("%s: written\n", line->c_str());
      lines.clear();
    } catch (const vtr::failure& e) {
      std::printf("%s: kept, since %s\n", line->c_str(), e.what());
    }
  }
}
// guide: end

struct thermometer_model {
  vtr::exec::executor* loop;
  std::size_t count = 0;
  vtr::task<std::optional<std::string>> next() {
    static constexpr std::array readings = {"12:00,24.1", "12:10,24.6", "12:20,25.2", "12:30,25.0"};
    if (count == readings.size())
      co_return std::nullopt;
    (void)co_await loop->sleep_for(vtr::time::seconds(600));
    co_return readings[count++];
  }
};

using contents = std::vector<std::byte>;
using sim_card = vtr::sd::testing::sim_card;

contents read_out(sim_card& card) {
  contents all;
  for (std::uint64_t i = 0; i < card.o_.blocks; ++i)
    all.insert(all.end(), card.block(i).begin(), card.block(i).end());
  return all;
}
void write_back(sim_card& card, const contents& all) {
  for (std::uint64_t i = 0; i < card.o_.blocks; ++i)
    std::ranges::copy_n(all.begin() + static_cast<std::ptrdiff_t>(i * 512), 512,
                        card.block(i).begin());
}

// What the gardener does at the PC.
vtr::task<void> at_the_pc(auto& pc) { co_await pc.append(log, "I have opened a window. Mia\n"); }
vtr::task<void> show(auto& pc) {
  std::array<char, 500> memory;
  if (const auto text = co_await pc.load(log, memory))
    std::printf("\n%s\n%.*s", log, static_cast<int>(text->size()), text->data());
}
template <class Work>
void on_a_pc(sim_card& card, Work work) {
  contents all = read_out(card);
  vtr::block::memory_device<> reader({.volatile_cache = false}, all, {}, {});
  vtr::any_drive pc(reader, {.ours = log});
  vtr::exec::run(work(pc), reader);
  write_back(card, all);
  card.power_cycle();
}

vtr::task<void> gardener(vtr::exec::executor& loop, sim_card& card) {
  (void)co_await loop.sleep_for(vtr::time::seconds(1500));
  on_a_pc(card, [](auto& pc) { return at_the_pc(pc); });
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock ticks{world};
  vtr::exec::executor loop{vtr::time::clock_ref(ticks)};
  sim_card inside{{.blocks = 16384}};
  vtr::sd::testing::sim_host controller{inside};
  controller.inserted.reset(); // no wire
  vtr::sd::card<vtr::sd::testing::sim_host, vtr::exec::executor> card(controller, loop);
  thermometer_model thermometer{&loop};

  vtr::any_drive drive(card, {.ours = log});
  vtr::exec::run(loop, drive.erase_and_format(), world, controller); // as it comes from the shop
  loop.spawn(gardener(loop, inside));
  vtr::exec::run(loop, write_down(drive, thermometer), world, controller);
  vtr::exec::run(loop, drive.close(), world, controller);
  on_a_pc(inside, [](auto& pc) { return show(pc); });
}
