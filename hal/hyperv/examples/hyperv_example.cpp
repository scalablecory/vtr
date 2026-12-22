// What the hypervisor under this process offers a guest: CPUID is unprivileged, so this
// runs anywhere. The rest of the component needs a guest kernel's privileges;
// platforms/x86_64-uefi/demo/hyperv_demo.cpp boots one.
#include <cstdio>
#include <vtr/hyperv/features.hpp>

namespace hv = vtr::hyperv;

int main() {
  const auto offered = hv::discover();
  if (!offered) {
    std::puts(hv::describe(hv::error::not_hyperv));
    return 0;
  }
  using p = hv::privilege;
  std::printf("Hyper-V: SynIC %d, synthetic timers %d (direct %d), reference TSC %d, "
              "hypercalls %d\n",
              offered->has(p::synic), offered->has(p::synthetic_timers), offered->direct_timers,
              offered->has(p::reference_tsc), offered->has(p::hypercalls));
  return 0;
}
