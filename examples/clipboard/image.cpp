// The clipboard as an image: it boots on a virtual machine of Hyper-V, with nothing else on it.
// The program is the one of hyperv-board's usage guide.
#include <string_view>
#include <vtr/platform/platform.hpp>

int clipboard_machine(void (*print)(std::string_view), void (*restart)()); // the guide's

namespace {

void print_line(std::string_view line) {
  vtr::platform::write(line.data(), line.size());
  vtr::platform::write("\n");
}

} // namespace

int vtr::platform::app_main() noexcept {
  return clipboard_machine(&print_line, [] { reset(); });
}
