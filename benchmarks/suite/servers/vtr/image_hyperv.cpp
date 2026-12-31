// The shop as a virtual machine of Hyper-V, without an operating system, on each of its processors.
// ../../on_hyperv.py starts it, with the words that image.cpp takes too.
#include <cstdint>
#include <exception>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv_board/board.hpp>
#include <vtr/net_config/watched_board.hpp>
#include <vtr/platform/multicore_board.hpp>
#include <vtr/platform/platform.hpp>

#include "counted_board.hpp"
#include "image_shop.hpp"

namespace {

using namespace vtr;
namespace hv = vtr::hyperv;

void print_line(std::string_view line) {
  platform::write(line.data(), line.size());
  platform::write("\n");
}

// The host's time, for what expires. Such a machine has no clock of its own that tells the date.
class host_clock {
public:
  explicit host_clock(hv::lanes_board& on) noexcept : on_(&on) {}
  // Awaited before anybody asks. Throws: what hv::read_host_time throws, as `io_failure`
  // (`no_clock`) where the machine's settings keep the time from it.
  task<void> learn() { told_ = co_await hv::read_host_time(on_->vm()); }
  [[nodiscard]] std::uint64_t unix_ms() const noexcept {
    // The board's loop goes by the clock that the reading is of.
    return static_cast<std::uint64_t>(told_.unix_ns_at(on_->loop().now()) / 1'000'000);
  }

private:
  hv::lanes_board* on_;
  hv::host_time told_; // from learn() on
};

} // namespace

int vtr::platform::app_main() noexcept try {
  // Not static: it leaves the host's bus as it ends.
  shop::counted_board<net::watched_board<platform::multicore<hv::board>>> board(&print_line);
  host_clock clock(board);
  return shop::run_image(board, clock, &print_line);
} catch (const std::exception& e) { // another hypervisor, or no memory
  return shop::failed(&print_line, e.what());
}
