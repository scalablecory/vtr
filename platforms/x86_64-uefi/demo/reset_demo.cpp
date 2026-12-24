// platform::reset(): the machine boots the image again. Under QEMU's -no-reboot that ends the
// guest with status 0 (reset_qemu). VTR_DEMO_HYPERV: the image links hal/hyperv's timer, for a
// CPU without an x2APIC, and waits first: a real host boots it again and again, and writes each
// reset to its event log.
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>
#ifdef VTR_DEMO_HYPERV
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>

namespace {
vtr::hyperv::page reference_page, message_page, event_page;
} // namespace
#endif

int vtr::platform::app_main() noexcept {
#ifdef VTR_DEMO_HYPERV
  const hyperv::features offered = hyperv::require_hyperv();
  const hyperv::reference_clock clock{offered, reference_page};
  hyperv::synic synic{offered, message_page, event_page};
  hyperv::idle_source idle{offered, clock, synic};
  const time::instant end = clock.now() + time::seconds(5);
  while (clock.now() < end)
    __builtin_ia32_pause();
#endif
  vtr::platform::print("reset demo: resetting\n");
  vtr::platform::reset();
}
