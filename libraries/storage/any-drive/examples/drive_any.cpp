// The gate of an orchard writes down when it opens and closes, on the card that somebody has put
// in, whether it has FAT or exFAT. Who puts one in sees what is on it. The cards, the gate and the
// day are simulated.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

// guide: gate
// A name that no other program gives a file: a card with this file on it is ours.
constexpr const char* log = "/orchard-gate.csv";

// Each time the gate moves. Lines that found no card wait for the next time.
vtr::task<void> write_down(auto& drive, auto& gate) {
  std::string lines;
  while (const auto event = co_await gate.next()) {
    lines += *event + "\n";
    try {
      co_await drive.append(log, lines);
      std::printf("%s: written\n", event->c_str());
      lines.clear();
    } catch (const vtr::failure& e) {
      std::printf("%s: later, since %s\n", event->c_str(), e.what());
    }
  }
}

// Each time somebody puts a card in.
vtr::task<void> greet(auto& drive, vtr::io::cancel_token stop) {
  while (co_await drive.changed(stop)) {
    try {
      co_await drive.append(log, ""); // makes the file, and so the card ours
      const auto files = co_await drive.list("/");
      const auto megabytes = static_cast<unsigned>(co_await drive.free_bytes() / 1'000'000);
      std::printf("a card with %zu files, and room for %u MB\n", files.size(), megabytes);
      for (const auto& file : files)
        std::printf("  %.*s, of %d-%02u-%02u\n", static_cast<int>(file.name.size()),
                    file.name.data(), file.changed.year, file.changed.month, file.changed.day);
    } catch (const vtr::failure& e) {
      std::printf("not a card for the gate: %s\n", e.what());
    }
  }
}
// guide: end

// 25 April 2027 from six in the morning on, as a real clock would say it.
struct day {
  vtr::exec::executor* loop;
  std::uint64_t unix_ms() const noexcept {
    return 1'808'632'800'000 + static_cast<std::uint64_t>(loop->now().ns / 1'000'000);
  }
  auto at(int hour, int minute) { // of that day
    const auto since_six = vtr::time::seconds(((hour - 6) * 60 + minute) * 60);
    return loop->sleep_until(vtr::time::instant{} + since_six);
  }
};

struct gate_model {
  day* today;
  std::size_t count = 0;
  vtr::task<std::optional<std::string>> next() {
    struct event {
      int hour, minute;
      const char* what;
    };
    static constexpr std::array<event, 5> events = {
        {{6, 10, "open"}, {9, 30, "closed"}, {12, 0, "open"}, {15, 45, "closed"}, {18, 5, "open"}}};
    if (count == events.size())
      co_return std::nullopt;
    const event one = events[count++];
    (void)co_await today->at(one.hour, one.minute);
    char line[32];
    std::snprintf(line, sizeof line, "%02d:%02d,%s", one.hour, one.minute, one.what);
    co_return std::string(line);
  }
};

// The slot, and what is on the card while it lies on the table.
struct slot_model {
  vtr::sd::testing::sim_card inside{{.blocks = 16384}};
  vtr::sd::testing::sim_host controller{inside};
  std::uint32_t serial = 1;

  using contents = std::vector<std::byte>;
  void put_in(const contents& card) {
    for (std::uint64_t i = 0; i < inside.o_.blocks; ++i)
      std::ranges::copy_n(card.begin() + static_cast<std::ptrdiff_t>(i * 512), 512,
                          inside.block(i).begin());
    inside.o_.serial = ++serial;
    inside.power_cycle();
    inside.removed = false;
    controller.present = true;
    ++*controller.inserted;
  }
  contents take_out() {
    contents card;
    for (std::uint64_t i = 0; i < inside.o_.blocks; ++i)
      card.insert(card.end(), inside.block(i).begin(), inside.block(i).end());
    inside.removed = true;
    controller.present = false;
    return card;
  }
};

// A card with a file of somebody's, as `Drive` makes it.
template <class Drive>
vtr::task<void> prepare(auto& card, const char* file) {
  Drive drive(card);
  co_await drive.erase_and_format();
  co_await drive.append(file, "something of theirs");
}

vtr::task<void> visitors(day& today, slot_model& slot, slot_model::contents small,
                         slot_model::contents large) {
  (void)co_await today.at(8, 0);
  slot.put_in(small);
  (void)co_await today.at(11, 0);
  slot.take_out();
  (void)co_await today.at(13, 0);
  slot.put_in(large);
  (void)co_await today.at(16, 0);
  slot.take_out();
  slot.put_in(slot_model::contents(16384 * 512)); // a new one
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock ticks{world};
  vtr::exec::executor loop{vtr::time::clock_ref(ticks)};
  day clock{&loop};
  gate_model gate{&clock};
  slot_model slot;
  using card_type = vtr::sd::card<vtr::sd::testing::sim_host, vtr::exec::executor>;
  card_type card(slot.controller, loop);

  // Two people's cards, prepared before the day begins.
  slot.put_in(slot_model::contents(16384 * 512));
  vtr::exec::run(loop, prepare<vtr::fat::drive<card_type>>(card, "/holiday.txt"), world,
                 slot.controller);
  const slot_model::contents small = slot.take_out();
  slot.put_in(slot_model::contents(16384 * 512));
  vtr::exec::run(loop, prepare<vtr::exfat::drive<card_type>>(card, "/song.txt"), world,
                 slot.controller);
  const slot_model::contents large = slot.take_out();

  // guide: main
  vtr::any_drive drive(card, clock, {.ours = log});
  vtr::io::cancel_source stopping;
  loop.spawn(greet(drive, stopping.token()));
  // guide: end
  loop.spawn(visitors(clock, slot, small, large));
  vtr::exec::run(loop, write_down(drive, gate), world, slot.controller);
  stopping.request_cancel();
  vtr::exec::drain(loop, world, slot.controller);
}
