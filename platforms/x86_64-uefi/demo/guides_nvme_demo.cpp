// The image code of nvme's usage guide, booted: hal/nvme/examples/nvme_pc.cpp itself is linked into
// this image (CMakeLists.txt), and says what is on each NVMe drive. It writes to none.
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>

int report_drives(vtr::x86_64::pci_config_access config, const vtr::pci::host_bridge& bridge,
                  void (*print)(const char*, ...));

int vtr::platform::app_main() noexcept {
  const int drives = report_drives(pci_config(), pci_bridge(), &print);
  print("%d drives\n", drives);
  return drives == 2 ? 0 : 1;
}
