// A door that counts how often it was opened, in a partition of its own on a card.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/kept/value.hpp>
#include <vtr/partition/disk.hpp>

namespace door {

namespace partition = vtr::partition;

struct settings {
  std::uint32_t opened = 0;
};

// What a card of the door holds: 1 MiB for the settings, and the rest for a log.
inline constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = 1 << 20},
                                                     {.name = "log"}};

// The settings at the beginning of their partition, safe from a power cut (vtr::kept).
auto kept_in(vtr::io::block_device auto& part) {
  return vtr::kept::value<settings>(part, {.at = 0, .name = "door"});
}

// Writes what a new partition has to hold at first. The log needs nothing.
vtr::task<void> prepare(vtr::io::block_device auto& part, std::string_view name) {
  if (name == "settings")
    co_await kept_in(part).claim(); // this place is ours
}

// Makes the two partitions on a blank card. On one that has them it does nothing.
vtr::task<void> make_partitions(vtr::io::block_device auto& card,
                                vtr::random::entropy_source auto& chance) {
  co_await partition::make_table(
      card, parts, chance, [](auto& part, std::string_view name) { return prepare(part, name); });
}

// The door opens. How often it did so far, with this time.
vtr::task<std::uint32_t> count_opening(vtr::io::block_device auto& card) {
  auto part = co_await partition::open(card, "settings"); // a disk that ends where it does
  auto kept = kept_in(part);
  settings now = co_await kept.load_or(settings{});
  ++now.opened;
  co_await kept.save(now);
  co_return now.opened;
}

} // namespace door
