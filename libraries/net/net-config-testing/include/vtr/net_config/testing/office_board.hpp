// net::testing::office_board: a computer in the office (office.hpp) that net::machine runs on, so
// that a device's program is tested as it is, with every address, name and bad day of the office:
//
//   net::testing::office office;
//   net::testing::office_board board(office);
//   net::machine net(board, {.hostname = "fridge-3"});
//   net::run(net, [](auto& on) { return report(on); });   // takes no time: the clock is a number
//   ... net.card().unplug(), office.dhcp.now = ... at any time
//
// A device's program runs until board.off(), as on the device's own board, and the test ends it
// with board.switch_off().
//
// Not for images.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/pluggable_card.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// One computer, beside office::machine, which stays without an address then. `at` outlives it.
class office_board {
public:
  using card_type = pluggable_card;
  // `number`: the last byte of its card's address, another one for each board; random numbers
  // follow from it, the same in each run. None of a neighbor's (10 to 49), 1, 2, 9 and 153.
  explicit office_board(office& at, std::uint8_t number = 200)
      : office_(&at), port_(at.network.seg, io::mac_address{{0x02, 0, 0, 0, 0, number}}),
        loop_(time::clock_ref(at.network.clock)), chance_(number),
        give_up_(at.network.w.now() + time::seconds(24 * 3600)) {}
  office_board(const office_board&) = delete;
  office_board& operator=(const office_board&) = delete;

  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] random::seeded_source& entropy() noexcept { return chance_; }
  pluggable_card make_card(buffer_pool& /*frames*/) noexcept { return pluggable_card(port_); }
  // The office's machines and its clock. A program that is still there after a day of the
  // office's time ends the test with a panic: it would never end.
  bool poll() noexcept { return office_->network.pass(); }
  void wait(time::instant deadline) noexcept {
    if (office_->network.w.now() > give_up_)
      vtr::panic("office_board: the program has not ended after a day");
    office_->network.w.wait(std::min(deadline, office_->network.deadline()));
  }

  // What a device's program ends by, and the test's switch for it, for good.
  [[nodiscard]] io::cancel_token off() noexcept { return power_.token(); }
  void switch_off() noexcept { power_.request_cancel(); }

  // The lines of net::machine::tell, for the test.
  void tell(std::string_view line) noexcept { told_.emplace_back(line); }
  [[nodiscard]] const std::vector<std::string>& told() const noexcept { return told_; }

private:
  office* office_;
  sim::packet_port port_;
  exec::executor loop_;
  random::seeded_source chance_;
  time::instant give_up_;
  io::cancel_source power_;
  std::vector<std::string> told_;
};

} // namespace vtr::net::testing
