// The shop as a program that needs no operating system: an image for a PC with one processor and an
// Intel network card. image.py starts it in QEMU, with the words that the shop on Linux is given.
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/crypto_features.hpp>

#include "pc_board.hpp"
#include "settings.hpp"

namespace {

using namespace vtr;

// The command line: its words, each with a zero behind it, and one more zero. image.py finds the
// mark in a copy of the image and writes them there, those of --certificate and --key being the
// texts of the files. `end` keeps the room in the file. Mirrored in image.py: change both.
struct command_line {
  char mark[32];
  char words[16 * 1024];
  char end;
};

} // namespace

// Not const, and seen from outside: else the compiler reads it before image.py has written it.
extern command_line shop_command_line;
constinit command_line shop_command_line{
    .mark = "vtr shop: its command line", .words = "", .end = 1};

namespace {

// At most as many as the usage has.
std::span<const std::string_view> given_words(std::array<std::string_view, 16>& out) {
  std::size_t count = 0;
  for (const char* at = shop_command_line.words; *at != '\0' && count < out.size(); ++count) {
    out[count] = at;
    at += out[count].size() + 1;
  }
  return std::span(out).first(count);
}

using board = pc_board<e1000::e1000e_chip>;

// The network of a PC that also knows the time, for what expires, and its processor, which
// encrypts.
class pc_network : public net::machine<board::card_type> {
public:
  // Throws: state_conflict (not_found) when the PC has no clock that goes; what net::machine
  // throws.
  explicit pc_network(board& on)
      : machine(on, {.hostname = "shop", .limits = {.connections = 4096}}), clock_(on.loop()) {}

  class clock {
  public:
    // The PC's clock tells whole seconds, so this waits for the next one: else it is late by up to
    // a second, and what expired still counts.
    explicit clock(const exec::executor& loop) : loop_(&loop) {
      const auto seconds = [] {
        const auto read = platform::rtc_seconds();
        if (!read)
          raise<state_conflict>(errc::not_found);
        return static_cast<std::uint64_t>(*read);
      };
      const std::uint64_t first = seconds();
      const time::instant asked = loop.now();
      do {
        began_ms_ = seconds() * 1000;
        begun_ = loop.now();
        if (begun_ - asked > time::seconds(2)) // it stands still
          raise<state_conflict>(errc::not_found);
      } while (began_ms_ == first * 1000);
    }
    [[nodiscard]] std::uint64_t unix_ms() const noexcept {
      return began_ms_ + static_cast<std::uint64_t>((loop_->now() - begun_).ns / 1'000'000);
    }

  private:
    const exec::executor* loop_;
    time::instant begun_;
    std::uint64_t began_ms_ = 0;
  };
  [[nodiscard]] clock& wall_clock() noexcept { return clock_; }
  // Asked once: in a virtual machine the question leaves the machine.
  [[nodiscard]] static crypto::cpu_features crypto_features() noexcept {
    static const crypto::cpu_features has = x86_64::crypto_features();
    return has;
  }

private:
  clock clock_;
};

} // namespace

int vtr::platform::app_main() noexcept try {
  std::array<std::string_view, 16> room;
  const auto asked = shop::read(given_words(room), 1);
  if (!asked) {
    print("shop: start this image with image.py, and give that what the shop takes:\n%s\n",
          shop::usage.data());
    return 2;
  }
  static board pc;
  static pc_network net(pc);
  static shop::services with(net, asked->servers);
  static shop::post_office others;
  static shop::techempower::cached_worlds rows;
  net::run(net, [&](auto& on) { return shop::serve(on, with, others, rows, *asked); });
  return 0;
} catch (const std::exception& e) {
  print("shop: %s\n", e.what());
  return 1;
}
