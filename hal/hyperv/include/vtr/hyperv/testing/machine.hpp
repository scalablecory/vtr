// A virtual machine on the simulated host (vmbus_host.hpp), for tests of programs that take a
// `guest` (guest.hpp), and for running them on a desk:
//
//   hv::testing::hypervisor hypervisor;
//   hv::testing::virtual_loop clock;
//   hv::testing::vmbus_host host(hypervisor, clock);
//   host.add(controller.device);
//   hv::testing::machine vm(host);
//   vm.run(program(vm));
//
// Its memory is watched: giving back a page that the host still has is among the host's
// `violations`.
#pragma once

#include "vmbus_host.hpp"
#include <cstddef>
#include <optional>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/heap_pages.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::testing {

// One at a time on a host, which outlives it.
class machine final : public guest {
public:
  explicit machine(vmbus_host& host)
      : guest(loop_, bus_, channels_, told_), clock_(&host.clock()), processor_(&host.hyper()),
        memory_(host), interrupts_({.privileges = ~std::uint64_t{0}, .direct_timers = true},
                                   pages_[0], pages_[1], {&host.hyper()}),
        loop_(vtr::time::clock_ref(host.clock())),
        bus_(loop_, host, interrupts_, {}, {}, vtr::hyperv::detail::record_pages()) {
    interrupts_.enable_source(vmbus_source, 0x40);
  }

  // Leases that the program took and has not given back.
  [[nodiscard]] int pages_out() const noexcept { return memory_.out; }
  // The next `pages` calls find no memory, if it is set.
  bool no_memory = false;

private:
  bool poll_events() noexcept override {
    processor_->looks();
    return clock_->poll();
  }
  void wait_events(vtr::time::instant deadline) noexcept override {
    if (!processor_->woken())
      clock_->wait(deadline);
  }
  vtr::lease take_pages(std::size_t count) noexcept override {
    return no_memory ? vtr::lease{} : memory_.take(count);
  }

  virtual_loop* clock_;
  hypervisor* processor_;
  std::optional<host_time> told_;
  std::vector<page> pages_{2};
  guest_memory memory_;
  basic_synic<access> interrupts_;
  vtr::exec::executor loop_;
  vmbus_interrupts channels_{interrupts_};
  vmbus bus_;
};

} // namespace vtr::hyperv::testing
