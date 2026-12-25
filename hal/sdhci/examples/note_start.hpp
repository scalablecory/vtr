// Notes on the card that the machine was started, in two files that a PC can read.
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/fat/drive.hpp>

// guide: note
// Names that only this program gives. By the first one it knows its own card again.
constexpr const char* count_file = "/pump-starts.txt";
constexpr const char* log_file = "/pump-log.txt";

template <class Card>
vtr::task<void> note_start(Card& card, void (*print)(const char*, ...)) {
  vtr::fat::drive drive(card, {.ours = count_file});
  try {
    std::array<char, 16> memory;
    const std::optional<std::string_view> before = co_await drive.load(count_file, memory);
    // A new card has no such file, and counting begins.
    const unsigned count =
        1 + vtr::charconv::to_integer<unsigned>(before.value_or("0")).value_or(0);

    const auto digits = vtr::charconv::format_integer(count, memory);
    memory[digits] = '\n';
    const std::string_view line(memory.data(), digits + 1);
    co_await drive.keep(count_file, line.substr(0, digits)); // the old number or this one
    co_await drive.append(log_file, line);                   // one line more
    print("start %u is on the card\n", count);
  } catch (const vtr::failure& failed) { // no card, a full one, one that was pulled out
    print("not on the card: %s\n", failed.what());
  }
}
// guide: end
